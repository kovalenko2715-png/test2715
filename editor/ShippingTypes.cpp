// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ShippingTypes.h"

#include <algorithm>

using namespace jasperengine;
using namespace jasperengine::editor;

const char* editor::buildPlatformName(BuildPlatform platform) {
    switch (platform) {
        case BuildPlatform::Windows: return "windows";
        case BuildPlatform::Linux: return "linux";
        case BuildPlatform::MacOS: return "macos";
        case BuildPlatform::Android: return "android";
        case BuildPlatform::IOS: return "ios";
        case BuildPlatform::Web: return "web";
    }
    return "linux";
}

bool editor::parseBuildPlatform(const std::string& name, BuildPlatform& out) {
    for (BuildPlatform platform : {BuildPlatform::Windows, BuildPlatform::Linux, BuildPlatform::MacOS, BuildPlatform::Android,
                                   BuildPlatform::IOS, BuildPlatform::Web}) {
        if (name == buildPlatformName(platform)) {
            out = platform;
            return true;
        }
    }
    if (name == "osx" || name == "mac") {
        out = BuildPlatform::MacOS;
        return true;
    }
    return false;
}

BuildPlatform editor::hostBuildPlatform() {
#if defined(_WIN32)
    return BuildPlatform::Windows;
#elif defined(__APPLE__)
    return BuildPlatform::MacOS;
#else
    return BuildPlatform::Linux;
#endif
}

bool editor::isDesktopPlatform(BuildPlatform platform) {
    return platform == BuildPlatform::Windows || platform == BuildPlatform::Linux || platform == BuildPlatform::MacOS;
}

const char* editor::buildMethodName(BuildMethod method) {
    switch (method) {
        case BuildMethod::Auto: return "auto";
        case BuildMethod::Prebuilt: return "prebuilt";
        case BuildMethod::Compile: return "compile";
    }
    return "auto";
}

bool editor::parseBuildMethod(const std::string& name, BuildMethod& out) {
    for (BuildMethod method : {BuildMethod::Auto, BuildMethod::Prebuilt, BuildMethod::Compile}) {
        if (name == buildMethodName(method)) {
            out = method;
            return true;
        }
    }
    return false;
}

const char* editor::engineLibraryModeName(EngineLibraryMode mode) {
    switch (mode) {
        case EngineLibraryMode::Prebuilt: return "prebuilt";
        case EngineLibraryMode::Local: return "local";
        default: return "auto";
    }
}

bool editor::parseEngineLibraryMode(const std::string& name, EngineLibraryMode& out) {
    for (EngineLibraryMode mode : {EngineLibraryMode::Auto, EngineLibraryMode::Prebuilt, EngineLibraryMode::Local}) {
        if (name == engineLibraryModeName(mode)) {
            out = mode;
            return true;
        }
    }
    return false;
}

const char* editor::androidFormatName(AndroidFormat format) {
    switch (format) {
        case AndroidFormat::Aab: return "aab";
        case AndroidFormat::ApkPerAbi: return "apk-per-abi";
        case AndroidFormat::Apk: return "apk";
    }
    return "aab";
}

bool editor::parseAndroidFormat(const std::string& name, AndroidFormat& out) {
    for (AndroidFormat format : {AndroidFormat::Aab, AndroidFormat::ApkPerAbi, AndroidFormat::Apk}) {
        if (name == androidFormatName(format)) {
            out = format;
            return true;
        }
    }
    return false;
}

const char* editor::androidRouteName(AndroidRoute route) {
    switch (route) {
        case AndroidRoute::Repack: return "repack";
        case AndroidRoute::Template: return "template";
        case AndroidRoute::None: break;
    }
    return "";
}

void editor::androidEngineLibraryResult(const std::vector<AndroidAbiEngineLibrary>& abis, std::string& state, std::string& id,
                                        std::vector<std::string>& reasons) {
    state.clear();
    id.clear();
    reasons.clear();
    if (abis.empty()) return;
    const bool allPrebuilt = std::all_of(abis.begin(), abis.end(), [](const AndroidAbiEngineLibrary& abi) { return abi.prebuilt; });
    state = allPrebuilt ? "prebuilt" : "local";
    for (const AndroidAbiEngineLibrary& abi : abis) {
        if (abi.prebuilt) {
            if (allPrebuilt) id += (id.empty() ? "" : ", ") + abi.id;
            continue;
        }
        const std::string reason = abi.reason.empty() ? std::string("Compile Locally chosen") : abi.reason;
        reasons.push_back(abis.size() > 1 ? abi.abi + ": " + reason : reason);
    }
}

std::vector<std::string> editor::platformBackends(BuildPlatform platform) {
    switch (platform) {
        case BuildPlatform::Windows: return {"d3d11", "glcore", "vulkan"};
        case BuildPlatform::Linux: return {"glcore", "vulkan", "gles3"};
        case BuildPlatform::MacOS: return {"metal", "glcore"};
        case BuildPlatform::Android: return {"gles3"};
        case BuildPlatform::IOS: return {"metal"};
        case BuildPlatform::Web: return {"gles3"};
    }
    return {"glcore"};
}

std::set<ShaderBackend> editor::sourceExportBackends(BuildPlatform platform) {
    switch (platform) {
        case BuildPlatform::Windows: return {ShaderBackend::GLCore, ShaderBackend::Vulkan, ShaderBackend::D3D11};
        case BuildPlatform::Linux: return {ShaderBackend::GLCore, ShaderBackend::Vulkan};
        case BuildPlatform::MacOS: return {ShaderBackend::MetalMacOS, ShaderBackend::GLCore};
        case BuildPlatform::Android: return {ShaderBackend::GLES3};
        case BuildPlatform::IOS: return {ShaderBackend::MetalIOS};
        case BuildPlatform::Web: return {ShaderBackend::GLES3};
    }
    return {};
}

const std::vector<ShaderBackend>& editor::hostDesktopBackends() {
#if defined(_WIN32)
    static const std::vector<ShaderBackend> backends = {ShaderBackend::GLCore, ShaderBackend::Vulkan, ShaderBackend::D3D11};
#elif defined(__APPLE__)
    // Vulkan is left out: MoltenVK has no VK_EXT_descriptor_buffer, which the renderer binds
    // through, so an export would build and then fail at startup
    static const std::vector<ShaderBackend> backends = {ShaderBackend::MetalMacOS, ShaderBackend::GLCore};
#else
    static const std::vector<ShaderBackend> backends = {ShaderBackend::GLCore, ShaderBackend::Vulkan};
#endif
    return backends;
}

std::string editor::normalizeBackend(const std::string& name) {
    if (name == "opengl" || name == "glcore" || name == "gl") return "glcore";
    if (name == "opengles" || name == "gles3" || name == "gles" || name == "webgl2") return "gles3";
    if (name == "vulkan") return "vulkan";
    if (name == "d3d11" || name == "directx" || name == "dx11") return "d3d11";
    if (name == "metal" || name == "metal-macos" || name == "metal-ios") return "metal";
    return "";
}

ShaderBackend editor::shaderBackendOf(BuildPlatform platform, const std::string& backend) {
    if (backend == "gles3") return ShaderBackend::GLES3;
    if (backend == "vulkan") return ShaderBackend::Vulkan;
    if (backend == "d3d11") return ShaderBackend::D3D11;
    if (backend == "metal") return platform == BuildPlatform::IOS ? ShaderBackend::MetalIOS : ShaderBackend::MetalMacOS;
    return ShaderBackend::GLCore;
}

std::string editor::platformArch(BuildPlatform platform) {
    switch (platform) {
        case BuildPlatform::Android:
        case BuildPlatform::MacOS: return "universal";
        case BuildPlatform::IOS: return "arm64";
        case BuildPlatform::Web: return "wasm32";
        default: return "x64";
    }
}
