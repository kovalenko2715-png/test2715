// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The vendor toolchains the editor finds but does not pin (docs/specs/S102-prebuilt-engine-library.md R8, R11, R19, R21):
// Visual Studio from a toolset floor, with its Update and Install actions, and Xcode or the Command Line Tools from a
// version floor. The parsing, the floor checks, the commands and the exit-code messages are portable (tested on every
// host); only running them is Windows- or macOS-only.

#include "Toolchains.h"

#include "util/CommandRunner.h"
#include "util/FileUtils.h"
#include "util/StringUtils.h"

#include "json.hpp"

#include <cctype>
#include <cstdlib>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

using namespace jasperengine;
using namespace jasperengine::editor;
using nlohmann::json;

namespace jasperengine::editor::toolchains {

namespace fs = std::filesystem;

namespace {

    constexpr const char* VS_REQUIREMENT = "Visual Studio 2022 17.14 or newer";

    std::string trimmed(std::string text) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
        size_t start = 0;
        while (start < text.size() && std::isspace(static_cast<unsigned char>(text[start]))) start++;
        return text.substr(start);
    }

}

// ---------------------------------------------------------------- Visual Studio

namespace vs {

std::vector<std::string> vswhereArguments() {
    return {"-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-format", "json"};
}

std::vector<Instance> parseVswhere(const std::string& text) {
    std::vector<Instance> out;
    const json list = json::parse(text, nullptr, false);
    if (list.is_discarded() || !list.is_array()) return out;
    for (const json& item : list) {
        if (!item.is_object() || !item.contains("installationPath") || !item["installationPath"].is_string()) continue;
        Instance instance;
        instance.installationPath = FileUtils::pathFromUtf8(item["installationPath"].get<std::string>());
        instance.installationVersion = item.value("installationVersion", std::string());
        instance.displayName = item.value("displayName", std::string());
        out.push_back(std::move(instance));
    }
    return out;
}

void fillToolsets(std::vector<Instance>& instances) {
    for (Instance& instance : instances) {
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(instance.installationPath / "VC" / "Tools" / "MSVC", ec)) {
            const std::string version = entry.path().filename().string();
            if (!entry.is_directory(ec) || version.empty() || !std::isdigit(static_cast<unsigned char>(version[0]))) continue;
            if (instance.toolset.empty() || versionLess(instance.toolset, version)) instance.toolset = version;
        }
    }
}

Probe check(const std::vector<Instance>& instances, const std::string& toolsetFloor) {
    Probe p;
    p.tool = VISUAL_STUDIO;
    p.displayName = "Visual Studio";
    p.requiredVersion = toolsetFloor;
    const Instance* newest = nullptr;
    for (const Instance& instance : instances)
        if (!instance.toolset.empty() && (!newest || versionLess(newest->toolset, instance.toolset))) newest = &instance;
    if (!newest) {
        p.status = Status::Missing;
        p.action = Action::InstallVisualStudio;
        p.message = std::string("This C++ build needs ") + VS_REQUIREMENT + " with the C++ desktop workload, and none was found";
        p.next = "jasperengine-editor toolchains install visual-studio";
        return p;
    }
    p.path = newest->installationPath;
    p.foundVersion = newest->toolset;
    p.displayName = newest->displayName.empty() ? "Visual Studio" : newest->displayName;
    if (versionLess(newest->toolset, toolsetFloor)) {
        p.status = Status::TooOld;
        p.action = Action::UpdateVisualStudio;
        p.message = std::string("This C++ build needs ") + VS_REQUIREMENT + " (found " +
                    (newest->installationVersion.empty() ? newest->toolset : newest->installationVersion) + " at " +
                    FileUtils::pathToUtf8(newest->installationPath) + ")";
        p.next = "jasperengine-editor toolchains install visual-studio";
        return p;
    }
    p.status = Status::Ready;
    return p;
}

fs::path installerPath() {
    const char* programFiles = std::getenv("ProgramFiles(x86)");
    const fs::path base = programFiles && *programFiles ? FileUtils::pathFromUtf8(programFiles) : fs::path("C:\\Program Files (x86)");
    return base / "Microsoft Visual Studio" / "Installer" / "setup.exe";
}

Command updateCommand(const fs::path& installer, const fs::path& installationPath, const fs::path& workingDirectory) {
    Command command;
    command.argv = {FileUtils::pathToUtf8(installer), "update", "--installPath", FileUtils::pathToUtf8(installationPath), "--passive",
                    "--norestart"};
    command.workingDirectory = workingDirectory;
    command.elevated = true;
    return command;
}

Command installCommand(const fs::path& bootstrapper, const fs::path& workingDirectory) {
    Command command;
    command.argv = {FileUtils::pathToUtf8(bootstrapper), "--add", "Microsoft.VisualStudio.Workload.NativeDesktop", "--passive"};
    command.workingDirectory = workingDirectory;
    command.elevated = true;
    return command;
}

const char* bootstrapperUrl() {
    return "https://aka.ms/vs/17/release/vs_community.exe";
}

std::string commandLine(const Command& command) {
    // CommandLineToArgvW's rules: backslashes double only before a quote
    std::string line;
    for (size_t i = 0; i < command.argv.size(); i++) {
        const std::string& argument = command.argv[i];
        if (i) line += ' ';
        const bool quote = argument.empty() || argument.find_first_of(" \t\n\v\"") != std::string::npos;
        if (!quote) {
            line += argument;
            continue;
        }
        line += '"';
        size_t backslashes = 0;
        for (char c : argument) {
            if (c == '\\') {
                backslashes++;
                continue;
            }
            if (c == '"') line.append(backslashes * 2 + 1, '\\');
            else line.append(backslashes, '\\');
            backslashes = 0;
            line += c;
        }
        line.append(backslashes * 2, '\\');
        line += '"';
    }
    return line;
}

bool exitCodeSucceeded(int exitCode) {
    return exitCode == 0 || exitCode == 3010 || exitCode == 1641;
}

std::string exitCodeMessage(int exitCode) {
    // https://learn.microsoft.com/en-us/visualstudio/install/use-command-line-parameters-to-install-visual-studio#error-codes
    switch (exitCode) {
        case 0: return "Visual Studio is up to date";
        case 3010: return "Visual Studio was updated; restart Windows before building";
        case 1641: return "Visual Studio was updated and Windows is restarting";
        case 740: return "Visual Studio was not updated: administrator rights were refused. Update Visual Studio again and accept the "
                         "Windows prompt, or ask your administrator";
        case 1001: return "Visual Studio was not updated: the Visual Studio Installer is already running. Close it and try again";
        case 1618: return "Visual Studio was not updated: another installation is running. Wait for it to finish and try again";
        case 1003: return "Visual Studio was not updated: Visual Studio is in use. Close every Visual Studio window and try again";
        case 8006: return "Visual Studio was not updated: Visual Studio processes are running. Close them and try again";
        case 1602:
        case 5004: return "Visual Studio was not updated: the update was cancelled";
        case 5003: return "Visual Studio was not updated: the installer could not be downloaded. Check the network and try again";
        case 5005: return "Visual Studio was not updated: the installer did not accept its command line (exit 5005)";
        case 5007: return "Visual Studio was not updated: this computer does not meet its requirements";
        case 8001: return "Visual Studio was not updated: the ARM machine check failed";
        case 8002: return "Visual Studio was not updated: the background download precheck failed";
        case 8003: return "Visual Studio was not updated: this installation is out of support and cannot be updated in place";
        case 8004: return "Visual Studio was not updated: its installation folder cannot be written";
        case 8005: return "Visual Studio was not updated: its downloaded files did not verify";
        case 8010: return "Visual Studio was not updated: this version of Windows is not supported";
        case -1073720687: return "Visual Studio was not updated: the installer could not connect. Check the network and try again";
        case -1073741510: return "Visual Studio was not updated: the Visual Studio Installer was closed before it finished";
        default:
            return "Visual Studio was not updated (exit " + std::to_string(exitCode) +
                   "): the installer's logs (dd_bootstrapper*, dd_client*, dd_setup*) in %TEMP% say why";
    }
}

int run(const Command& command, std::string& error) {
#ifdef _WIN32
    if (command.argv.empty()) {
        error = "no command";
        return -1;
    }
    Command rest = command;
    rest.argv.erase(rest.argv.begin());
    bool bad = false;
    const std::wstring file = StringUtils::utf8ToWString(command.argv[0], bad);
    const std::wstring parameters = StringUtils::utf8ToWString(commandLine(rest), bad);
    const std::wstring directory = command.workingDirectory.wstring();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = command.elevated ? L"runas" : L"open";
    info.lpFile = file.c_str();
    info.lpParameters = parameters.c_str();
    info.lpDirectory = directory.empty() ? nullptr : directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info)) {
        // the UAC prompt refused is what the installer reports as 740
        if (GetLastError() == ERROR_CANCELLED) return 740;
        error = "cannot start " + command.argv[0] + " (Windows error " + std::to_string(GetLastError()) + ")";
        return -1;
    }
    if (!info.hProcess) {
        error = "Windows started " + command.argv[0] + " without a process to wait for";
        return -1;
    }
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hProcess);
    return static_cast<int>(code);
#else
    (void)command;
    error = "Visual Studio runs on Windows only";
    return -1;
#endif
}

std::vector<Instance> findInstances() {
#ifdef _WIN32
    std::vector<Instance> instances = parseVswhere(CommandRunner::vswhere(vswhereArguments(), 30000));
    fillToolsets(instances);
    return instances;
#else
    return {};
#endif
}

}  // namespace vs

// ---------------------------------------------------------------- Xcode

namespace xcode {

std::string parseXcodebuildVersion(const std::string& output) {
    const size_t at = output.find("Xcode ");
    if (at == std::string::npos) return "";
    size_t end = at + 6;
    while (end < output.size() && (std::isdigit(static_cast<unsigned char>(output[end])) || output[end] == '.')) end++;
    return output.substr(at + 6, end - at - 6);
}

std::string parseCommandLineToolsVersion(const std::string& output) {
    const size_t at = output.find("version: ");
    if (at == std::string::npos) return "";
    const size_t end = output.find('\n', at);
    return trimmed(output.substr(at + 9, end == std::string::npos ? std::string::npos : end - at - 9));
}

Probe check(const std::string& target, const std::string& xcodeVersion, const std::string& cltVersion, const std::string& floor) {
    Probe p;
    p.tool = target == "ios" ? XCODE : XCODE_CLT;
    p.displayName = target == "ios" ? "Xcode" : "Xcode or its Command Line Tools";
    p.requiredVersion = floor;
    if (!xcodeVersion.empty() && !versionLess(xcodeVersion, floor)) {
        p.status = Status::Ready;
        p.foundVersion = xcodeVersion;
        p.displayName = "Xcode " + xcodeVersion;
        return p;
    }
    // the Command Line Tools build only when they are the active developer folder, where xcodebuild finds no Xcode: an
    // active Xcode compiles with its own toolchain, whatever Command Line Tools are installed beside it
    if (target != "ios" && xcodeVersion.empty() && !cltVersion.empty() && !versionLess(cltVersion, floor)) {
        p.status = Status::Ready;
        p.foundVersion = cltVersion;
        p.displayName = "Command Line Tools for Xcode " + cltVersion;
        return p;
    }
    // iOS builds only with Xcode: the Command Line Tools found are not an iOS toolchain of any version
    p.foundVersion = !xcodeVersion.empty() ? xcodeVersion : target == "ios" ? std::string() : cltVersion;
    p.status = p.foundVersion.empty() ? Status::Missing : Status::TooOld;
    const std::string found = !xcodeVersion.empty() ? " (found Xcode " + xcodeVersion + ")"
                              : !cltVersion.empty() ? " (found the Command Line Tools " + cltVersion + ")"
                                                    : std::string();
    if (target == "ios") {
        p.action = Action::InstallXcode;
        p.message = "This iOS build needs Xcode " + floor + " or newer" + found + ": install it from the App Store";
    } else {
        // the Command Line Tools need no Apple ID, and xcode-select installs the newest for this macOS
        if (!xcodeVersion.empty() && !cltVersion.empty() && !versionLess(cltVersion, floor)) {
            p.action = Action::InstallXcode;
            p.message = "This macOS C++ build needs Xcode " + floor + " or newer (the active Xcode is " + xcodeVersion +
                        "). The Command Line Tools " + cltVersion + " are installed: select them with `sudo xcode-select -s "
                        "/Library/Developer/CommandLineTools`, or update Xcode";
        } else {
            p.action = Action::InstallCommandLineTools;
            p.message = "This macOS C++ build needs Xcode " + floor + " or newer, or the Command Line Tools for Xcode " + floor + " or newer" + found;
            p.next = "jasperengine-editor toolchains install xcode-clt";
        }
    }
    return p;
}

std::vector<std::string> installCommandLineToolsCommand() {
    return {"xcode-select", "--install"};
}

std::string findXcodeVersion() {
#ifdef __APPLE__
    return parseXcodebuildVersion(CommandRunner::capture({"xcodebuild", "-version"}, 30000));
#else
    return "";
#endif
}

std::string findCommandLineToolsVersion() {
#ifdef __APPLE__
    return parseCommandLineToolsVersion(CommandRunner::capture({"pkgutil", "--pkg-info=com.apple.pkg.CLTools_Executables"}, 30000));
#else
    return "";
#endif
}

}  // namespace xcode

}  // namespace jasperengine::editor::toolchains
