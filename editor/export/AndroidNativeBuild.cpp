// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "export/AndroidNativeBuild.h"

#include "io/AtomicFile.h"
#include "json.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    std::string nativeReadAll(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return {};
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    // the NDK's prebuilt toolchain of this host
    fs::path nativeHostPrebuilt(const fs::path& ndk) {
#if defined(_WIN32)
        return ndk / "toolchains" / "llvm" / "prebuilt" / "windows-x86_64";
#elif defined(__APPLE__)
        // (one universal toolchain, under its historical name)
        return ndk / "toolchains" / "llvm" / "prebuilt" / "darwin-x86_64";
#else
        return ndk / "toolchains" / "llvm" / "prebuilt" / "linux-x86_64";
#endif
    }

    fs::path nativeExe(const fs::path& path) {
#if defined(_WIN32)
        return fs::path(path.string() + ".exe");
#else
        return path;
#endif
    }

    // CMake reads backslashes as escapes in cached paths
    std::string nativeCMakePath(const fs::path& path) {
        std::string out = path.generic_string();
        return out;
    }

}

androidnative::NativeTools androidnative::nativeTools(const toolchains::AndroidToolset& toolset) {
    NativeTools tools;
    std::error_code ec;
    tools.ndk = toolset.ndk;
    tools.toolchainFile = toolset.ndk / "build" / "cmake" / "android.toolchain.cmake";
    tools.cmake = nativeExe(toolset.cmake / "bin" / "cmake");
    tools.ninja = nativeExe(toolset.cmake / "bin" / "ninja");
    const fs::path prebuilt = nativeHostPrebuilt(toolset.ndk);
    tools.llvmStrip = nativeExe(prebuilt / "bin" / "llvm-strip");
    tools.llvmObjcopy = nativeExe(prebuilt / "bin" / "llvm-objcopy");
    tools.sysrootLib = prebuilt / "sysroot" / "usr" / "lib";
    // Pkg.Revision = 28.2.13676358
    std::istringstream properties(nativeReadAll(toolset.ndk / "source.properties"));
    for (std::string line; std::getline(properties, line);) {
        if (line.rfind("Pkg.Revision", 0) != 0) continue;
        const size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        std::string value = line.substr(equals + 1);
        value.erase(0, value.find_first_not_of(" \t"));
        value.erase(value.find_last_not_of(" \t\r") + 1);
        tools.ndkRevision = value;
    }
    for (const fs::path& file : {tools.toolchainFile, tools.cmake, tools.ninja, tools.llvmStrip, tools.llvmObjcopy}) {
        if (!fs::is_regular_file(file, ec)) tools.missing.push_back(file.generic_string());
    }
    if (tools.ndkRevision.empty()) tools.missing.push_back((toolset.ndk / "source.properties").generic_string());
    return tools;
}

std::string androidnative::abiTriple(const std::string& abi) {
    if (abi == "arm64-v8a") return "aarch64-linux-android";
    if (abi == "armeabi-v7a") return "arm-linux-androideabi";
    if (abi == "x86_64") return "x86_64-linux-android";
    return {};
}

fs::path androidnative::cxxShared(const NativeTools& tools, const std::string& abi) {
    return tools.sysrootLib / abiTriple(abi) / CXX_SHARED;
}

std::vector<std::string> androidnative::readCMakeArgs(const fs::path& file) {
    std::vector<std::string> args;
    std::istringstream text(nativeReadAll(file));
    for (std::string line; std::getline(text, line);) {
        line.erase(0, line.find_first_not_of(" \t"));
        line.erase(line.find_last_not_of(" \t\r") + 1);
        if (line.empty() || line[0] == '#') continue;
        args.push_back(line);
    }
    return args;
}

std::vector<std::string> androidnative::configureArguments(const NativeTools& tools, const Configure& configure) {
    // what the Android Gradle plugin passes for an externalNativeBuild (the NDK's CMake guide,
    // "Command Line"), then the template's own arguments
    std::vector<std::string> argv = {tools.cmake.string(),
                                     "-G", "Ninja",
                                     "-DCMAKE_MAKE_PROGRAM=" + nativeCMakePath(tools.ninja),
                                     "-DCMAKE_TOOLCHAIN_FILE=" + nativeCMakePath(tools.toolchainFile),
                                     "-DANDROID_NDK=" + nativeCMakePath(tools.ndk),
                                     "-DANDROID_ABI=" + configure.abi,
                                     "-DANDROID_PLATFORM=android-" + std::to_string(configure.minSdk),
                                     "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=" + nativeCMakePath(configure.buildDir / "lib")};
    for (const std::string& arg : configure.sharedArgs) argv.push_back(arg);
    // the template's build types: RelWithDebInfo both (the plugin's for a release variant, and the
    // template's debug variant), whose symbols R5 keeps; debug is a Development Build
    argv.push_back("-DCMAKE_BUILD_TYPE=RelWithDebInfo");
    if (configure.development) {
        argv.push_back("-DJASPERENGINE_DEVELOPMENT_BUILD=ON");
        argv.push_back("-DJASPERENGINE_HTMLUI_DEBUGGER=ON");
    }
    if (!configure.graphicBackend.empty()) argv.push_back("-DGRAPHIC_BACKEND=" + configure.graphicBackend);
    for (const auto& [name, dir] : configure.packageDirs) argv.push_back("-D" + name + "_DIR=" + nativeCMakePath(dir));
    if (!configure.prebuiltEngine.empty()) argv.push_back("-DJASPERENGINE_PREBUILT_ENGINE=" + nativeCMakePath(configure.prebuiltEngine));
    argv.push_back("-S");
    argv.push_back(nativeCMakePath(configure.sourceDir));
    argv.push_back("-B");
    argv.push_back(nativeCMakePath(configure.buildDir));
    return argv;
}

std::string androidnative::kitId(const NativeTools& tools, const Configure& configure) {
    std::string id = "android\n" + tools.ndk.generic_string() + "\n" + tools.ndkRevision + "\n" + tools.cmake.generic_string() + "\n" +
                     configure.abi + "\nminSdk " + std::to_string(configure.minSdk) + "\n" + (configure.development ? "development" : "release") +
                     "\n" + configure.graphicBackend + "\n" + configure.prebuiltEngine.generic_string() + "\n" +
                     configure.sourceDir.lexically_normal().generic_string();
    for (const std::string& arg : configure.sharedArgs) id += "\n" + arg;
    return id;
}

fs::path androidnative::builtLibrary(const fs::path& buildDir) {
    return buildDir / "lib" / LIBRARY;
}

std::vector<std::string> androidnative::stripArguments(const NativeTools& tools, const fs::path& input, const fs::path& output) {
    return {tools.llvmStrip.string(), "--strip-unneeded", "-o", output.string(), input.string()};
}

bool androidnative::isDebugSymbolsLevel(const std::string& level) {
    return level == DEBUG_SYMBOLS_FULL || level == DEBUG_SYMBOLS_SYMBOL_TABLE || level == DEBUG_SYMBOLS_NONE;
}

std::string androidnative::gradleDebugSymbolLevel(const std::string& level) {
    if (level == DEBUG_SYMBOLS_SYMBOL_TABLE) return "SYMBOL_TABLE";
    if (level == DEBUG_SYMBOLS_NONE) return "NONE";
    return "FULL";
}

std::string androidnative::gradleDebugSymbolLevelLine(const std::string& level) {
    return "debugSymbolLevel = '" + gradleDebugSymbolLevel(level) + "'";
}

bool androidnative::bundlesDebugMetadata(const std::string& level, bool development, bool appBundle, bool buildAndRun) {
    return !development && appBundle && !buildAndRun && gradleDebugSymbolLevel(level) != "NONE";
}

std::vector<std::string> androidnative::debugMetadataArguments(const NativeTools& tools, const fs::path& input, const fs::path& output,
                                                               const std::string& level) {
    return {tools.llvmObjcopy.string(), level == DEBUG_SYMBOLS_SYMBOL_TABLE ? "--strip-debug" : "--only-keep-debug", input.string(), output.string()};
}

std::string androidnative::debugMetadataFile(const std::string& library, const std::string& level) {
    return library + (level == DEBUG_SYMBOLS_SYMBOL_TABLE ? ".sym" : ".dbg");
}

std::string androidnative::debugMetadataPath(const std::string& abi, const std::string& library, const std::string& level) {
    return "com.android.tools.build.debugsymbols/" + abi + "/" + debugMetadataFile(library, level);
}

bool androidnative::readPrefabPackage(const fs::path& root, PrefabPackage& package, std::string& error) {
    const std::string text = nativeReadAll(root / "prefab.json");
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (text.empty() || json.is_discarded() || !json.is_object() || !json.contains("name") || !json["name"].is_string()) {
        error = "not a prefab package (no prefab.json with a name): " + root.generic_string();
        return false;
    }
    package.name = json["name"].get<std::string>();
    package.root = root;
    return true;
}

bool androidnative::writePrefabConfig(const PrefabPackage& package, const std::string& abi, const fs::path& outDir,
                                      std::map<std::string, fs::path>& packageDirs, std::string& error) {
    std::error_code ec;
    std::vector<fs::path> modules;
    for (const auto& entry : fs::directory_iterator(package.root / "modules", ec))
        if (entry.is_directory(ec)) modules.push_back(entry.path());
    std::sort(modules.begin(), modules.end());
    if (modules.empty()) {
        error = "the prefab package " + package.name + " has no modules (" + package.root.generic_string() + ")";
        return false;
    }
    // the shape of what the plugin's prefab step writes: one IMPORTED target per module
    std::string config = "# " + package.name + " for " + abi + ", from its prefab package (written by the editor)\n";
    for (const fs::path& module : modules) {
        const std::string name = module.filename().string();
        const std::string target = package.name + "::" + name;
        const fs::path libs = module / "libs" / ("android." + abi);
        fs::path library;
        std::string kind = "INTERFACE";
        for (const char* file : {".a", ".so"}) {
            const fs::path candidate = libs / ("lib" + name + file);
            if (fs::is_regular_file(candidate, ec)) {
                library = candidate;
                kind = std::string(file) == ".a" ? "STATIC" : "SHARED";
                break;
            }
        }
        // a module without a library for this ABI and with libraries for others is not for it
        if (library.empty() && fs::is_directory(module / "libs", ec) && !fs::is_empty(module / "libs", ec)) continue;
        config += "if(NOT TARGET " + target + ")\n    add_library(" + target + " " + kind + " IMPORTED)\n";
        config += "    set_target_properties(" + target + " PROPERTIES\n";
        if (!library.empty()) config += "        IMPORTED_LOCATION \"" + library.generic_string() + "\"\n";
        config += "        INTERFACE_INCLUDE_DIRECTORIES \"" + (module / "include").generic_string() + "\")\nendif()\n";
    }
    const fs::path dir = outDir / package.name;
    const io::WriteResult written = io::writeFileAtomic(dir / (package.name + "Config.cmake"), config);
    const io::WriteResult version = io::writeFileAtomic(dir / (package.name + "ConfigVersion.cmake"),
                                                        "set(PACKAGE_VERSION_COMPATIBLE TRUE)\nset(PACKAGE_VERSION_EXACT TRUE)\n");
    if (!written.ok() || !version.ok()) {
        error = "cannot write the prefab config of " + package.name + ": " + io::describeWriteError(written.ok() ? version : written);
        return false;
    }
    packageDirs[package.name] = dir;
    return true;
}

const std::vector<androidnative::PinnedAar>& androidnative::pinnedAars() {
    // app/build.gradle's dependencies (androidx.games), the versions R4 records in the archive
    static const std::vector<PinnedAar> aars = {
        {"game-activity", "androidx.games:games-activity:3.0.5", "619fd47907eb1db4294ee1b770af90181d44a41d54e7a555457e3d92efe3c6cb"},
        {"games-frame-pacing", "androidx.games:games-frame-pacing:2.0.0", "41f6af8ce94e14062e3d7bee5ff368e9fc226629765316d2f66a678c459a0df3"},
    };
    return aars;
}

std::string androidnative::mavenAarUrl(const std::string& coordinate) {
    // group:name:version -> <group as path>/<name>/<version>/<name>-<version>.aar
    const size_t first = coordinate.find(':');
    const size_t second = coordinate.find(':', first + 1);
    if (first == std::string::npos || second == std::string::npos) return {};
    std::string group = coordinate.substr(0, first);
    std::replace(group.begin(), group.end(), '.', '/');
    const std::string name = coordinate.substr(first + 1, second - first - 1);
    const std::string version = coordinate.substr(second + 1);
    return "https://dl.google.com/android/maven2/" + group + "/" + name + "/" + version + "/" + name + "-" + version + ".aar";
}
