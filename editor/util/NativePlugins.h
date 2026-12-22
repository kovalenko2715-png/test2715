// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The project's native plugins folder, plugins/native/ (feature native-bridge,
// docs/mcp/guide/native-bridge.md):
//   android/  java/**.java, kotlin/**.kt (any .java/.kt below android/), libs/*.aar *.jar, res/**,
//             AndroidManifest.xml (a library manifest, merged), proguard-rules.pro
//   apple/    .m .mm .h .c .cpp .swift (iOS and macOS)
//   ios/      the same kinds plus .framework .xcframework .a (iOS only)
//   macos/    the same kinds (macOS only)
//   web/      .js (a <script> each, before the engine's, in name order)
//   cpp/      .cpp .h: a C++ source root of the Play library and every export
// Used by the exports, the Play library, Project Settings > Native Plugins and the
// native_plugins MCP tool.

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor::NativePlugins {

    namespace fs = std::filesystem;

    // "plugins/native"
    fs::path relativeRoot();
    // <project>/plugins/native
    fs::path root(const fs::path& projectPath);

    // The platform folders, in this order
    const std::vector<std::string>& platformNames();   // android, apple, ios, macos, web, cpp

    // The plugin manifest that makes a folder below plugins/native a drop-in plugin folder
    // (S103 R19): plugins/native/<Name>/plugin.yaml, with the same platform folders inside
    constexpr const char* PLUGIN_MANIFEST = "plugin.yaml";

    struct Scan {
        fs::path root;          // absolute
        bool exists = false;    // plugins/native is a folder
        // files below each flat platform folder, relative to it, generic separators, sorted;
        // hidden files and folders (".x", the atomic-write temporaries among them), build/
        // folders and the editor's .meta sidecars are skipped. Folders that are bundles
        // (.framework, .xcframework, .bundle) are listed as one entry, not their content.
        std::map<std::string, std::vector<std::string>> files;   // platform -> files

        // A drop-in plugin folder: plugins/native/<name>/ holding plugin.yaml
        struct Folder {
            std::string name;
            std::map<std::string, std::vector<std::string>> files;   // platform -> files, relative to <name>/<platform>
        };
        // in name order (case-insensitive)
        std::vector<Folder> folders;
        // the other folders below plugins/native: neither a platform folder nor a plugin (ignored)
        std::vector<std::string> ignored;

        bool has(const std::string& platform) const;
        // the files of a platform with one of the extensions (".java", ...; lowercase)
        std::vector<std::string> filesWith(const std::string& platform, const std::vector<std::string>& extensions) const;
        size_t count(const std::string& platform) const;
        // the flat folder's and every plugin folder's files of a platform, below plugins/native
        // ("android/A.kt", then "AdsKit/android/B.kt"); with `extensions`, those only
        std::vector<std::string> allFiles(const std::string& platform, const std::vector<std::string>& extensions = {}) const;
        // a plugin folder has files of the platform, or the flat folder has
        bool hasAny(const std::string& platform) const;
    };
    Scan scan(const fs::path& projectPath);

    // "AdsKit" for "AdsKit/android/x.kt", "" for "android/x.kt" (a path below plugins/native)
    std::string pluginOf(const std::string& nativePath);

    // A plugin as the sources show it (best effort: for listings, not for the build)
    struct PluginInfo {
        std::string name;
        // platform -> files (relative to plugins/native: "android/A.kt", "AdsKit/android/A.kt")
        std::map<std::string, std::vector<std::string>> files;
        std::vector<std::string> methods;                        // sorted, unique
    };
    // Every plugin of the flat folders and the plugin folders: Android classes (file names of .java/.kt), Apple classes
    // (file names of .m/.mm/.swift), Web objects (JasperNative.register("Name", ...)), C++
    // plugins (JASPERENGINE_NATIVE_PLUGIN(Name)); methods parsed from the sources
    std::vector<PluginInfo> listPlugins(const Scan& scan);

    // The Lua mocks: <luaDir>/native_mocks/*.lua names (without .lua), sorted
    std::vector<std::string> listMocks(const fs::path& luaDir);
    // The mocks of the plugin folders (plugins/native/<Name>/mocks/*.lua): mock name -> file,
    // below plugins/native; a lua/native_mocks one of the same name wins
    std::map<std::string, std::string> listFolderMocks(const Scan& scan);

    // Plugin name -> "Java/Kotlin plugins run only on Android" style message for the plugins
    // that `running` cannot run ("android", "ios", "macos" (Xcode), "macos-cmake" (no Swift), "web",
    // "desktop" = Linux/Windows):
    // NativeBridge::setPlatformOnlyPlugins of editor Play and the exports (a call to one fails
    // with "unavailable" there). Plugins with a C++ implementation are not listed.
    std::map<std::string, std::string> platformOnlyPlugins(const std::vector<PluginInfo>& plugins, const std::string& running);

    // The platform the editor's Play runs plugins of: "macos-cmake" on a Mac (its Objective-C
    // plugins are in the Play library), else "desktop"
    std::string editorPlatform();

    // macOS editor Play: Objective-C classes stay loaded for the editor's life (dyld never
    // unloads an image with Objective-C), so plugin sources of apple/ or macos/ changed since the
    // first Play of this editor run warn once that a restart runs the new code. No-op elsewhere.
    void warnStaleObjectiveC(const fs::path& projectPath);

    // The platform folder `path` is in, flat or in a plugin folder, as "android", "ios", ... (""
    // when `path` is in none)
    std::string platformOf(const fs::path& projectPath, const fs::path& path);

    // A file the editor keeps beside a project file and no build reads: an asset's .meta
    bool isEditorSidecar(const fs::path& path);
    // What the scan and the exports' copies of plugin folders and SDK bundles leave out: hidden
    // names (".DS_Store", the atomic-write temporaries, ".git"), build/ folders and the editor's
    // sidecars. A copied one would break a framework's or bundle's signature seal.
    bool isSkippedEntry(const fs::path& path, bool directory);

    // An SDK of plugins/native/apple or macos as the macOS Xcode target takes it
    struct MacosSdk {
        std::string path;        // below plugins/native: "macos/Ads.framework"
        // what links, below plugins/native: the path, or an .xcframework's macOS library
        // ("apple/Ads.xcframework/macos-arm64_x86_64/Ads.framework")
        std::string library;
        std::string headers;     // an .xcframework library's headers folder ("" when none)
        bool embedded = false;   // a dynamic library: the app carries it in Frameworks/
        bool resource = false;   // a resource .bundle: the app carries it as a resource
    };
    // The .framework, .xcframework (with a macOS library), .a and .bundle entries of apple/ and
    // macos/, flat then each plugin folder's, in the scan's order
    std::vector<MacosSdk> macosSdks(const Scan& scan);

    // CMake lines compiling the Objective-C (and C/C++) sources of plugins/native/apple and
    // macos (and those of each plugin folder) into `target` on macOS, with -fobjc-arc and the macos.frameworks linked ("" when
    // there are none). rootExpression: where plugins/native is ("${PROJECT_ROOT}/plugins/native");
    // includeDir: the folder of JasperNative.h. Swift is left out (Xcode builds only).
    // The SDKs (macosSdks) are linked as the Xcode project links them; an executable `target`
    // also gets the dynamic ones in Frameworks/ (its rpath; without headers and signed, as Xcode's
    // CodeSignOnCopy and RemoveHeadersOnCopy do) and the resource bundles as resources: Contents/
    // of a .app, or beside an unbundled executable, where its NSBundle.mainBundle looks. A
    // library finds the dynamic ones where they are.
    std::string macosCMake(const Scan& scan, const std::string& target, const std::string& rootExpression,
                           const std::vector<std::string>& frameworks, const std::string& includeDir, bool executable = true);

    // "" when `xml` is well-formed element content (several elements, comments and text are
    // fine; the android:, tools: and other prefixes need no declaration), else what is wrong
    // ("line 2: mismatched element ...")
    std::string xmlFragmentError(const std::string& xml);

    // ---- Apple SDK bundles of the plugin folders
    // The binary is a static archive ("!<arch>\n"): linked, not embedded
    bool isStaticArchive(const fs::path& binary);
    // The binary of a .framework (X.framework/X, or Versions/Current/X on macOS); empty if none
    fs::path frameworkBinary(const fs::path& framework);
    // The binary of an .xcframework's first library (its Info.plist AvailableLibraries[0])
    fs::path xcframeworkBinary(const fs::path& xcframework);
    // An .xcframework's library for `platform` ("macos", "ios"; not a simulator or Mac Catalyst
    // one), relative to it ("macos-arm64_x86_64/Ads.framework"), with its headers folder
    // (relative too, "" when none); empty when it has none for the platform
    fs::path xcframeworkLibrary(const fs::path& xcframework, const std::string& platform, fs::path* headers = nullptr);

    // ---- scaffolding (Create Plugin dialog, native_plugins create)

    struct MethodSpec {
        std::string name;
        bool async = false;
    };

    struct CreateOptions {
        std::string name;                      // a valid identifier (PascalCase recommended)
        std::vector<std::string> platforms;    // android, ios, macos, web, cpp
        std::string androidLanguage = "java";  // java | kotlin
        std::string appleLanguage = "objc";    // objc | swift
        std::string package = "com.example.plugins";   // Java/Kotlin package
        std::vector<MethodSpec> methods;
        bool overwrite = false;
        // R19's layout: the files go into the plugin folder plugins/native/<name>/ (its platform
        // folders, the mock in mocks/), with a plugin.yaml when it has none; false: the flat folders
        bool folder = false;
    };

    struct CreatedFile {
        std::string path;       // project-relative, generic separators
        bool overwritten = false;
    };

    // Creates plugins/native/<Name>/ (S103 R19, New Plugin Folder): a commented plugin.yaml and
    // the empty platform folders it names (each with a .gitkeep). Refuses (false, nothing written)
    // a name that is not a plugin name or a folder that exists. `written`: project-relative paths.
    bool createFolder(const fs::path& projectPath, const std::string& name, const std::vector<std::string>& platforms,
                      std::vector<CreatedFile>& written, std::string& error);

    // Validates the options ("" when they are fine)
    std::string validate(const CreateOptions& options);
    // The files create() writes, project-relative (generic separators), in write order
    std::vector<std::string> plannedFiles(const fs::path& projectPath, const fs::path& luaPath, const CreateOptions& options);
    // Writes every file of the plugin plus <luaPath>/native_mocks/<Name>.lua (luaPath: the
    // project's absolute Lua folder; with `folder`, plugins/native/<Name>/mocks/<Name>.lua). Refuses (false, nothing written) when a file exists and
    // overwrite is false.
    bool create(const fs::path& projectPath, const fs::path& luaPath, const CreateOptions& options,
                std::vector<CreatedFile>& written, std::string& error);

}
