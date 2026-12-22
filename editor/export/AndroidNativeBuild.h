// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The native library of an Android Compile build, made in the editor
// (docs/specs/S103-android-compile-in-editor.md R3-R5): per ABI, engine/CMakeLists.txt configured
// with the pinned NDK's android.toolchain.cmake and the arguments the Gradle template passes
// (engine/workspaces/androidstudio/cmake-args.txt, D2), linked on S102's engine library archive of
// that ABI or in the shared compile tree, then stripped as the Android Gradle plugin strips it.
// GameActivity and Swappy (R4): an engine library archive brings them (its configure imports them);
// in the shared tree they come from the AARs the template pins, as CMake config files written here
// for their prefab packages, which find_package(game-activity) and find_package(games-frame-pacing) read.

#include "toolchains/Toolchains.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace jasperengine::editor::androidnative {

    // the target's library, and the NDK's C++ runtime packaged beside it
    inline constexpr const char* LIBRARY = "libjasperengine-android.so";
    inline constexpr const char* CXX_SHARED = "libc++_shared.so";

    // What the native build runs, from the managed Android toolset (toolchains::android)
    struct NativeTools {
        std::filesystem::path ndk;
        std::filesystem::path toolchainFile;   // <ndk>/build/cmake/android.toolchain.cmake
        std::filesystem::path cmake;           // <sdk>/cmake/3.22.1/bin/cmake
        std::filesystem::path ninja;           // beside it
        std::filesystem::path llvmStrip;       // <ndk>/toolchains/llvm/prebuilt/<host>/bin/llvm-strip
        std::filesystem::path llvmObjcopy;
        std::filesystem::path sysrootLib;      // <ndk>/toolchains/llvm/prebuilt/<host>/sysroot/usr/lib
        std::string ndkRevision;               // source.properties' Pkg.Revision
        std::vector<std::string> missing;      // each file the toolset lacks
        bool ok() const { return missing.empty(); }
    };
    NativeTools nativeTools(const toolchains::AndroidToolset& toolset);

    // "aarch64-linux-android" for arm64-v8a, ... ("" for an ABI the NDK does not build)
    std::string abiTriple(const std::string& abi);
    // the NDK's libc++_shared.so of an ABI
    std::filesystem::path cxxShared(const NativeTools& tools, const std::string& abi);

    // engine/workspaces/androidstudio/cmake-args.txt: one argument per line, '#' comments
    std::vector<std::string> readCMakeArgs(const std::filesystem::path& file);

    struct Configure {
        std::string abi;
        unsigned int minSdk = 24;               // AndroidProjectSettings::MIN_SDK_FLOOR
        std::filesystem::path sourceDir;       // the compile tree (its CMakeLists.txt and project/)
        std::filesystem::path buildDir;
        bool development = false;              // Development Build: the Gradle debug variant's arguments
        std::string graphicBackend = "gles3";
        std::vector<std::string> sharedArgs;   // readCMakeArgs
        std::map<std::string, std::filesystem::path> packageDirs;   // find_package's <name>_DIR
        std::filesystem::path prebuiltEngine;  // S102 R7: the archive's directory ("" the shared tree)
    };
    // the configure's argv (argv[0] the pinned CMake)
    std::vector<std::string> configureArguments(const NativeTools& tools, const Configure& configure);
    // what decides whether a build tree can be reused (CMake cannot change toolchains in place)
    std::string kitId(const NativeTools& tools, const Configure& configure);
    // the built library in a configured tree
    std::filesystem::path builtLibrary(const std::filesystem::path& buildDir);

    // R5: as the Android Gradle plugin's strip task (llvm-strip --strip-unneeded), so a repacked
    // library equals the one a Gradle build packages
    std::vector<std::string> stripArguments(const NativeTools& tools, const std::filesystem::path& input, const std::filesystem::path& output);
    // Project Settings > Android > Debug Symbols (android.debugSymbols): the native debug metadata a release App Bundle
    // carries for Google Play, as the Android Gradle plugin's ndk.debugSymbolLevel names it. Full: function names, files
    // and lines; Symbol Table: function names; None: none. The build keeps the full symbols whatever the level
    // (Exporter::keepBuildSymbols).
    inline constexpr const char* DEBUG_SYMBOLS_FULL = "full";
    inline constexpr const char* DEBUG_SYMBOLS_SYMBOL_TABLE = "symbol_table";
    inline constexpr const char* DEBUG_SYMBOLS_NONE = "none";
    bool isDebugSymbolsLevel(const std::string& level);
    // ndk.debugSymbolLevel's value: FULL, SYMBOL_TABLE or NONE (an unknown level is full)
    std::string gradleDebugSymbolLevel(const std::string& level);
    // the line of the Gradle template's release build type the export and the template build write the level into
    inline constexpr const char* GRADLE_DEBUG_SYMBOL_LEVEL_LINE = "debugSymbolLevel = 'FULL'";
    std::string gradleDebugSymbolLevelLine(const std::string& level);
    // whether a package carries native debug metadata: a release App Bundle (not a Build And Run APK) of a level but none
    bool bundlesDebugMetadata(const std::string& level, bool development, bool appBundle, bool buildAndRun);
    // a release App Bundle's native debug metadata, as AGP's ExtractNativeDebugMetadataTask makes it: llvm-objcopy
    // --only-keep-debug into <lib>.dbg (full), --strip-debug into <lib>.sym (symbol table), packaged under BUNDLE-METADATA/
    std::vector<std::string> debugMetadataArguments(const NativeTools& tools, const std::filesystem::path& input,
                                                    const std::filesystem::path& output, const std::string& level = DEBUG_SYMBOLS_FULL);
    // the BUNDLE-METADATA path of a library's debug metadata
    std::string debugMetadataPath(const std::string& abi, const std::string& library, const std::string& level = DEBUG_SYMBOLS_FULL);
    // the file name the metadata of `library` is made under (<lib>.dbg or <lib>.sym)
    std::string debugMetadataFile(const std::string& library, const std::string& level);

    // ---- prefab packages (R4)

    // An AAR's prefab/ folder (prefab.json, modules/<module>/{include, libs/android.<abi>/})
    struct PrefabPackage {
        std::string name;                      // prefab.json's name: "game-activity"
        std::filesystem::path root;            // the prefab/ folder
    };
    // reads prefab.json; false + error when it is not a prefab folder
    bool readPrefabPackage(const std::filesystem::path& root, PrefabPackage& package, std::string& error);
    // <outDir>/<name>/<name>Config.cmake (and ConfigVersion) with one IMPORTED target per module
    // (<name>::<module>: STATIC for a .a, SHARED for a .so, INTERFACE for headers only) for the
    // ABI; packageDirs gets <name> -> its folder
    bool writePrefabConfig(const PrefabPackage& package, const std::string& abi, const std::filesystem::path& outDir,
                           std::map<std::string, std::filesystem::path>& packageDirs, std::string& error);

    // The AARs the Gradle template pins (app/build.gradle), whose prefab packages a build without
    // an engine library archive takes: name, Maven coordinate, sha256
    struct PinnedAar {
        const char* name;
        const char* coordinate;
        const char* sha256;
    };
    const std::vector<PinnedAar>& pinnedAars();
    // Google's Maven URL of a coordinate's .aar
    std::string mavenAarUrl(const std::string& coordinate);

}
