// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The words of a build for a target (docs/specs/S30-shipping.md D1): which platform, which
// method (a prebuilt player, or the CMake build of a source export), which Android package.

#include "shader/ShaderBuildTypes.h"

#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace jasperengine::editor {

    enum class BuildPlatform { Windows, Linux, MacOS, Android, IOS, Web };
    enum class BuildMethod { Auto, Prebuilt, Compile };
    // what a compiled build links (docs/specs/S102-prebuilt-engine-library.md R5, R11, R12, R15): the prebuilt engine
    // library when it fits, always it, or the engine compiled locally
    enum class EngineLibraryMode { Auto, Prebuilt, Local };
    // an Android build's package: an App Bundle (Google Play serves each device its ABI's split;
    // the default), one APK per selected ABI, or one universal APK of every selected ABI (an
    // explicit choice: it carries every ABI's engine library)
    enum class AndroidFormat { Apk, Aab, ApkPerAbi };
    // how an Android Compile build packages (docs/specs/S103-android-compile-in-editor.md R2): the
    // player template repacked with the editor-built native libraries, or a project template that
    // Gradle builds once per Android dependency set and every build then repacks
    enum class AndroidRoute { None, Repack, Template };

    // "windows" "linux" "macos" "android" "ios" "web"
    const char* buildPlatformName(BuildPlatform platform);
    bool parseBuildPlatform(const std::string& name, BuildPlatform& out);
    BuildPlatform hostBuildPlatform();
    bool isDesktopPlatform(BuildPlatform platform);

    const char* buildMethodName(BuildMethod method);
    bool parseBuildMethod(const std::string& name, BuildMethod& out);
    // "auto" "prebuilt" "local"
    const char* engineLibraryModeName(EngineLibraryMode mode);
    bool parseEngineLibraryMode(const std::string& name, EngineLibraryMode& out);

    // "aab" "apk-per-abi" "apk" (the universal APK)
    const char* androidFormatName(AndroidFormat format);
    bool parseAndroidFormat(const std::string& name, AndroidFormat& out);
    // "repack" "template" ("" for None)
    const char* androidRouteName(AndroidRoute route);

    // what an Android Compile build's ABI links (S102 R5, one archive per ABI): an engine library
    // archive, or the shared compile tree and why
    struct AndroidAbiEngineLibrary {
        std::string abi;
        bool prebuilt = false;
        std::string id;                    // the archive's runtime id
        std::filesystem::path dir;         // where it is installed
        std::string reason;                // why not prebuilt
    };
    // S102 R12 across the ABIs: "prebuilt" with the archives' ids when every ABI linked one, else
    // "local" with each local ABI's reason ("<abi>: <reason>" when there are several ABIs)
    void androidEngineLibraryResult(const std::vector<AndroidAbiEngineLibrary>& abis, std::string& state, std::string& id,
                                    std::vector<std::string>& reasons);

    // the backends a platform's players exist for (R11), the first its default; names are the
    // runtime ids' (glcore gles3 vulkan d3d11 metal)
    std::vector<std::string> platformBackends(BuildPlatform platform);
    // the shader backends a source export compiles for a target platform (the Build Settings
    // window's presets and MCP build_project's): the backends its engine build supports
    std::set<ShaderBackend> sourceExportBackends(BuildPlatform platform);
    // the graphics APIs a Desktop player of this host can use, the first the default
    const std::vector<ShaderBackend>& hostDesktopBackends();
    // a backend as the CLI and MCP name it ("opengl", "opengles", "vulkan", "d3d11", "metal",
    // "metal-macos", "metal-ios", or the runtime names) -> runtime name; empty when unknown
    std::string normalizeBackend(const std::string& name);
    ShaderBackend shaderBackendOf(BuildPlatform platform, const std::string& backend);
    // the arch of the platform's runtimes (x64, universal, arm64, wasm32)
    std::string platformArch(BuildPlatform platform);

    // a warning of a build with a stable code (W-ICON-NONWINDOWS, W-MAC-UNSIGNED...)
    struct BuildWarning {
        std::string code;
        std::string message;
    };

    // S99 R14: a downgrade a build took (a compile instead of the prebuilt player, a bigger player
    // variant, textures left uncompressed): build_project's report lists them
    struct BuildFallback {
        std::string step;
        std::string from;
        std::string to;
        std::string reason;
    };

}
