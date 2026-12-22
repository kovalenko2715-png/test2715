// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ExternalTools.h"

#include "AppSettings.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

using namespace jasperengine::editor;

namespace jasperengine::editor::platform {

namespace fs = std::filesystem;

namespace {

    bool executable(const fs::path& path) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) return false;
#ifdef _WIN32
        return true;
#else
        return (fs::status(path, ec).permissions() & (fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec)) != fs::perms::none;
#endif
    }

#ifdef _WIN32
    // "10.0.22621.0" < "10.0.26100.0", part by part
    bool versionLess(const std::string& a, const std::string& b) {
        size_t i = 0, j = 0;
        while (i < a.size() || j < b.size()) {
            unsigned long x = 0, y = 0;
            while (i < a.size() && a[i] != '.') x = x * 10 + static_cast<unsigned long>(std::isdigit(static_cast<unsigned char>(a[i])) ? a[i] - '0' : 0), i++;
            while (j < b.size() && b[j] != '.') y = y * 10 + static_cast<unsigned long>(std::isdigit(static_cast<unsigned char>(b[j])) ? b[j] - '0' : 0), j++;
            if (x != y) return x < y;
            i++;
            j++;
        }
        return false;
    }
#endif

    std::vector<std::string> candidates(const std::string& name) {
#ifdef _WIN32
        if (fs::path(name).has_extension()) return {name};
        return {name + ".exe", name + ".bat", name + ".cmd", name};
#else
        return {name};
#endif
    }

}

fs::path ExternalTools::findOnPath(const std::string& name) {
    const char* path = std::getenv("PATH");
    if (!path) return {};
#ifdef _WIN32
    const char separator = ';';
#else
    const char separator = ':';
#endif
    std::string list = path;
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(separator, start);
        if (end == std::string::npos) end = list.size();
        const std::string dir = list.substr(start, end - start);
        start = end + 1;
        if (dir.empty()) continue;
        for (const std::string& file : candidates(name))
            if (executable(fs::path(dir) / file)) return fs::path(dir) / file;
        if (end == list.size()) break;
    }
    return {};
}

ToolLocation ExternalTools::find(const std::string& name, const std::string& preference, const std::vector<std::string>& envVars,
                                 const std::string& subdir, const std::string& hint) {
    ToolLocation location{name, {}, "", hint};
    auto inDir = [&](const fs::path& dir) -> fs::path {
        for (const std::string& file : candidates(name)) {
            if (executable(dir / file)) return dir / file;
            if (executable(dir / "bin" / file)) return dir / "bin" / file;
        }
        return {};
    };
    if (!preference.empty()) {
        const std::string configured = AppSettings::getExternalToolPath(preference);
        if (!configured.empty()) {
            if (executable(configured)) location.path = configured;
            else location.path = inDir(configured);
            if (!location.path.empty()) {
                location.source = "preferences";
                return location;
            }
        }
    }
    for (const std::string& var : envVars) {
        const char* value = std::getenv(var.c_str());
        if (!value || !*value) continue;
        const fs::path dir = subdir.empty() ? fs::path(value) : fs::path(value) / subdir;
        location.path = inDir(dir);
        if (!location.path.empty()) {
            location.source = var;
            return location;
        }
    }
    location.path = findOnPath(name);
    if (!location.path.empty()) location.source = "PATH";
    return location;
}

ToolLocation ExternalTools::steamcmd() {
    return find("steamcmd", "steamcmd", {"STEAMCMD_HOME"}, "", "SteamCMD (https://developer.valvesoftware.com/wiki/SteamCMD)");
}

ToolLocation ExternalTools::signtool() {
    ToolLocation location = find("signtool", "signtool", {}, "", "the Windows SDK's SignTool (Visual Studio Installer > Windows SDK, or "
                                                                 "https://developer.microsoft.com/windows/downloads/windows-sdk/)");
#ifdef _WIN32
    if (location.found()) return location;
    // the newest SDK's x64 signtool: Windows Kits\10\bin\<version>\x64
    for (const char* var : {"ProgramFiles(x86)", "ProgramFiles"}) {
        const char* root = std::getenv(var);
        if (!root || !*root) continue;
        const fs::path bin = fs::path(root) / "Windows Kits" / "10" / "bin";
        std::error_code ec;
        std::vector<fs::path> versions;
        for (fs::directory_iterator it(bin, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_directory(ec) && it->path().filename().string().rfind("10.", 0) == 0) versions.push_back(it->path());
        std::sort(versions.begin(), versions.end(), [](const fs::path& a, const fs::path& b) { return versionLess(b.filename().string(), a.filename().string()); });
        for (const fs::path& version : versions) {
            if (executable(version / "x64" / "signtool.exe")) {
                location.path = version / "x64" / "signtool.exe";
                location.source = "Windows SDK";
                return location;
            }
        }
    }
#endif
    return location;
}

ToolLocation ExternalTools::osslsigncode() {
    return find("osslsigncode", "osslsigncode", {}, "", "osslsigncode (apt install osslsigncode, brew install osslsigncode, or "
                                                        "https://github.com/mtrojnar/osslsigncode)");
}

ToolLocation ExternalTools::artifactSigningDlib() {
    static const char* const name = "Azure.CodeSigning.Dlib.dll";
    ToolLocation location{"Azure.CodeSigning.Dlib.dll", {}, "",
                          "Microsoft's Artifact Signing Client Tools (winget install -e --id Microsoft.Azure.ArtifactSigningClientTools), or "
                          "JASPER_ARTIFACT_SIGNING_DLIB set to its x64 Azure.CodeSigning.Dlib.dll"};
    std::error_code ec;
    auto inDir = [&ec](const fs::path& dir) -> fs::path {
        for (const fs::path& sub : {fs::path(), fs::path("bin") / "x64", fs::path("x64"), fs::path("bin")})
            if (fs::is_regular_file(dir / sub / name, ec)) return dir / sub / name;
        return {};
    };
    if (const char* value = std::getenv("JASPER_ARTIFACT_SIGNING_DLIB"); value && *value) {
        location.path = fs::is_regular_file(value, ec) ? fs::path(value) : inDir(value);
        if (location.found()) location.source = "JASPER_ARTIFACT_SIGNING_DLIB";
        return location;
    }
    // where the Client Tools installer (and the older Trusted Signing one) put it
    const std::pair<const char*, const char*> installs[] = {
        {"ProgramFiles(x86)", "ArtifactSigningClientTools"}, {"ProgramFiles", "ArtifactSigningClientTools"},
        {"LOCALAPPDATA", "ArtifactSigningClientTools"}, {"LOCALAPPDATA", "MicrosoftTrustedSigningClientTools"}};
    for (const auto& [var, folder] : installs) {
        const char* root = std::getenv(var);
        if (!root || !*root) continue;
        location.path = inDir(fs::path(root) / "Microsoft" / folder);
        if (location.found()) {
            location.source = folder;
            return location;
        }
    }
    return location;
}

ToolLocation ExternalTools::rcodesign() {
    return find("rcodesign", "rcodesign", {}, "", "apple-codesign's rcodesign (https://github.com/indygreg/apple-platform-rs)");
}

ToolLocation ExternalTools::codesign() {
    return find("codesign", "", {}, "", "Xcode's command line tools (macOS)");
}

ToolLocation ExternalTools::xcodebuild() {
    return find("xcodebuild", "", {}, "", "Xcode (macOS)");
}

ToolLocation ExternalTools::objcopy() {
    return find("objcopy", "", {}, "", "binutils");
}

ToolLocation ExternalTools::strip() {
    return find("strip", "", {}, "", "binutils");
}

ToolLocation ExternalTools::ssh() {
    return find("ssh", "ssh", {}, "", "OpenSSH");
}

ToolLocation ExternalTools::scp() {
    return find("scp", "scp", {}, "", "OpenSSH");
}

}  // namespace jasperengine::editor::platform
