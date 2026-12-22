// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The toolchains a native build needs, which the editor probes and installs itself
// (docs/specs/S102-prebuilt-engine-library.md R8, R11, R18-R21, D9; docs/specs/S103-android-compile-in-editor.md R1, D4).
//
// - Pinned tools, installed on demand under <user cache>/jasperengine/toolchains/ (JASPER_TOOLCHAINS_DIR overrides it):
//   the Android set (Temurin JDK 21, the SDK command-line tools, build-tools, the platform of the project's targetSdk,
//   NDK r28c, CMake 3.22.1, and Gradle 9.6.0 for a template build), emsdk 6.0.10, and on Linux hosts the Clang toolchain
//   with its glibc 2.35 sysroot. Each download is checked against the SHA-256 compiled into the editor
//   (ToolchainHashes.gen.h, written by tools/toolchains/gen_toolchain_hashes.py from tools/toolchains/*.json), unpacked
//   into a temporary sibling and renamed into place complete: a refused, failed or cancelled install leaves nothing.
//   JASPER_LINUX_TOOLCHAIN_DIR names a Linux toolchain unpacked elsewhere (the build images'), taken when its stamps are
//   the pinned one's.
// - Vendor tools with a floor, which the editor finds but does not pin: Visual Studio (a toolset of 14.44 or newer; an
//   older one offers Update Visual Studio, none offers Install Visual Studio) and Xcode 26.1.1 or newer (or, for a macOS
//   game, the Command Line Tools of that version).
// - A user's own tool is used only when chosen in Preferences > External Tools (androidSdk, jdk, gradle, emsdk paths, and
//   the Linux compiler choice); its probe then says pinned=false, and the build reports that it is unpinned. Nothing is
//   taken from PATH or the environment on its own.
//
// Everything here is blocking: run probes that start processes and every install on a worker thread.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::editor::toolchains {

    // The tool ids (also the CLI's operands, with the group names below)
    inline constexpr const char* JDK = "jdk";
    inline constexpr const char* ANDROID_CMDLINE_TOOLS = "android-cmdline-tools";
    inline constexpr const char* ANDROID_LICENCES = "android-licences";
    inline constexpr const char* ANDROID_BUILD_TOOLS = "android-build-tools";
    inline constexpr const char* ANDROID_PLATFORM = "android-platform";   // of ProbeContext::androidTargetSdk
    inline constexpr const char* ANDROID_NDK = "android-ndk";
    inline constexpr const char* ANDROID_CMAKE = "android-cmake";
    inline constexpr const char* GRADLE = "gradle";
    inline constexpr const char* EMSDK = "emsdk";
    inline constexpr const char* LINUX_CLANG = "linux-clang";             // the Clang toolchain and its sysroot, one tool
    inline constexpr const char* VISUAL_STUDIO = "visual-studio";
    inline constexpr const char* XCODE = "xcode";
    inline constexpr const char* XCODE_CLT = "xcode-clt";

    // Groups: "android" (the fast route: jdk, cmdline-tools, licences, build-tools, platform, ndk, cmake),
    // "android-template" (android + gradle), "web" (emsdk), "linux" (linux-clang)
    std::vector<std::string> expandGroup(const std::string& toolOrGroup);
    // every tool id and group name, for messages and --help
    const std::vector<std::string>& toolIds();
    const std::vector<std::string>& groupNames();

    enum class Status {
        Ready,          // usable: the pinned version (or the user's own, chosen in Preferences: Probe::pinned false)
        Missing,        // not installed
        WrongVersion,   // another version where the pinned one belongs (a user's own tool of another version)
        TooOld,         // below the floor (Visual Studio, Xcode)
        Damaged,        // installed but incomplete or altered
        LicenceNeeded,  // the Android SDK licences are not accepted
        Unavailable,    // this editor cannot install it on this host (no pin for this OS, a release not published yet)
    };
    // "ready" "missing" "wrong_version" "too_old" "damaged" "licence_needed" "unavailable"
    const char* statusCode(Status status);

    // What fixes a tool that is not Ready
    enum class Action {
        None,
        Install,                   // the pinned download (install())
        AcceptLicences,            // the SDK licence dialog (install() with InstallOptions::licences)
        UpdateVisualStudio,        // vs::updateCommand
        InstallVisualStudio,       // vs::installCommand
        InstallCommandLineTools,   // xcode::installCommandLineToolsCommand
        InstallXcode,              // from the App Store: the editor cannot
    };
    // "none" "install" "accept_licences" "update_visual_studio" "install_visual_studio" "install_command_line_tools"
    // "install_xcode"
    const char* actionCode(Action action);

    // What a probe needs to know about the build
    struct ProbeContext {
        unsigned int androidTargetSdk = 36;     // the platform package (Project Settings > Android)
        std::string xcodeFloor = "26.1.1";      // an engine library archive's recorded Xcode (S102 R19) overrides it
        std::string vsToolsetFloor = "14.44";   // MSVC toolset (VS 2022 17.14)
        std::filesystem::path root;             // the toolchains root ("" = toolchainsRoot())
    };

    struct Probe {
        std::string tool;                // a tool id
        std::string displayName;         // "Android NDK r28c"
        Status status = Status::Missing;
        std::string message;             // why it is unusable, for people ("" when Ready); a Ready unpinned tool says so
        std::string requiredVersion;     // the pin or the floor
        std::string foundVersion;        // "" when nothing was found
        std::filesystem::path path;      // where it is: the install, the user's own, a Visual Studio's installationPath
        bool pinned = true;              // false: the user's own tool (Preferences), so a build's parity does not hold
        Action action = Action::None;
        std::string next;                // the command that fixes it: "jasperengine-editor toolchains install android"
        uint64_t downloadBytes = 0;      // what Install downloads (0: nothing, or not an install)
        bool ok() const { return status == Status::Ready; }
    };

    // <user cache>/jasperengine/toolchains, or JASPER_TOOLCHAINS_DIR
    std::filesystem::path toolchainsRoot();

    Probe probe(const std::string& tool, const ProbeContext& context = {});
    // every tool of these ids and groups, in install order
    std::vector<Probe> probeAll(const std::vector<std::string>& toolsOrGroups, const ProbeContext& context = {});

    // A build blocked by its tools (S102 R5: toolchain reasons never fall back on their own; R21; AC11): the first
    // problem's fix as one button. The build flow adds the explicit Compile Locally opt-in beside it.
    struct Block {
        std::string message;            // every problem, one per line
        Action fix = Action::None;
        std::string fixLabel;           // "Install Android NDK r28c (722 MB)", "Update Visual Studio"
        std::string next;               // the CLI command (MCP and CLI put it in `next`)
        std::vector<std::string> tools; // the tools that are not Ready
    };
    std::optional<Block> blockFor(const std::vector<Probe>& probes);

    // ---- install

    struct LicenceText {
        std::string id;                 // "android-sdk-license"
        std::string text;               // as sdkmanager printed it
    };
    // Shows one licence and returns the user's answer. Called on the install's thread, which waits for it.
    using LicencePrompt = std::function<bool(const LicenceText& licence)>;

    struct InstallProgress {
        std::string tool;
        std::string step;               // "download" "verify" "extract" "licences" "configure"
        uint64_t done = 0;              // bytes of this step
        uint64_t total = 0;             // 0: unknown
    };

    struct InstallOptions {
        ProbeContext context;
        const std::atomic<bool>* cancel = nullptr;
        std::function<void(const InstallProgress&)> progress;
        std::function<void(const std::string&)> output;   // the lines of the tools it runs (sdkmanager, emsdk)
        // Required to install the Android SDK packages: sdkmanager --licenses asks, the user answers through this,
        // and the editor never answers for the user. Without it the install stops with LicenceNeeded.
        LicencePrompt licences;
        bool reinstall = false;         // install a Ready tool again
    };

    struct InstallResult {
        bool ok = false;
        bool cancelled = false;
        std::vector<std::string> installed;   // tool ids installed now
        std::string error;                    // what failed and what to do
        std::vector<Probe> after;             // the probes once done
    };

    // Installs the pinned tools of these ids and groups that are not Ready, in dependency order (the JDK before the
    // command-line tools, the licences before the packages). Vendor tools (Visual Studio, Xcode) are not installed here.
    InstallResult install(const std::vector<std::string>& toolsOrGroups, const InstallOptions& options);
    bool remove(const std::string& tool, const ProbeContext& context, std::string& error);

    // ---- where the tools are, for the builds

    struct AndroidToolset {
        std::filesystem::path sdk;            // ANDROID_HOME / ANDROID_SDK_ROOT of every tool the build runs
        std::filesystem::path ndk;            // <sdk>/ndk/28.2.13676358
        std::filesystem::path cmake;          // <sdk>/cmake/3.22.1 (bin/cmake, bin/ninja)
        std::filesystem::path buildTools;     // <sdk>/build-tools/35.0.0
        std::filesystem::path androidJar;     // <sdk>/platforms/android-<targetSdk>/android.jar
        std::filesystem::path jdk;            // JAVA_HOME
        std::filesystem::path gradleUserHome; // GRADLE_USER_HOME of the template build (the wrapper's distribution is there)
        bool pinned = true;                   // false: a user's own SDK, JDK or Gradle
        std::vector<Probe> problems;          // each tool that is not Ready
        bool ok() const { return problems.empty(); }
    };
    AndroidToolset android(const ProbeContext& context, bool withGradle);

    // The emsdk of a prebuilt web build: the pinned one only (a user's own emsdk is for the shared tree, S102 R8)
    struct EmsdkToolset {
        std::filesystem::path root;           // EMSDK
        std::optional<Probe> problem;
    };
    EmsdkToolset emsdk(const ProbeContext& context);

    // Linux C++ builds (S102 R18, R20): the pinned Clang toolchain, or the system compiler when Preferences say so
    struct LinuxToolchain {
        bool system = false;                  // Preferences > External Tools > Linux Compiler: the system's
        std::string name;                     // "linux-x64-clang-23.1.6-r1": CMake's -DJASPER_LINUX_TOOLCHAIN_EXPECT
        std::filesystem::path root;           // <toolchains>/<name>, or JASPER_LINUX_TOOLCHAIN_DIR: CMake's -DJASPER_LINUX_TOOLCHAIN_DIR
        std::filesystem::path sysroot;        // <root>/sysroot
        std::string llvmVersion;
        std::string revision;                 // "r<N>"
        std::optional<Probe> problem;
    };
    LinuxToolchain linuxToolchain(const ProbeContext& context);

    // ---- Visual Studio (S102 R21): vswhere, the toolset floor, Update and Install

    namespace vs {
        struct Instance {
            std::filesystem::path installationPath;
            std::string installationVersion;  // "17.14.36301.6"
            std::string displayName;          // "Visual Studio Community 2022"
            std::string toolset;              // the newest VC\Tools\MSVC\<version> ("14.44.35207"), "" when none
        };
        // `vswhere -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json -utf8`
        std::vector<std::string> vswhereArguments();
        // its output; toolsets left empty (fillToolsets reads them)
        std::vector<Instance> parseVswhere(const std::string& json);
        // the newest <installationPath>/VC/Tools/MSVC/<version> of each instance
        void fillToolsets(std::vector<Instance>& instances);
        // the newest instance against the floor: Ready, TooOld (UpdateVisualStudio) or Missing (InstallVisualStudio)
        Probe check(const std::vector<Instance>& instances, const std::string& toolsetFloor = "14.44");

        struct Command {
            std::vector<std::string> argv;    // argv[0]: the program
            std::filesystem::path workingDirectory;
            bool elevated = false;            // run through UAC
        };
        // "C:\Program Files (x86)\Microsoft Visual Studio\Installer\setup.exe"
        std::filesystem::path installerPath();
        // setup.exe update --installPath <dir> --passive --norestart, elevated, in `workingDirectory` (never the Installer
        // folder, as Microsoft's documentation requires: the editor passes its own temporary folder)
        Command updateCommand(const std::filesystem::path& installer, const std::filesystem::path& installationPath,
                              const std::filesystem::path& workingDirectory);
        // the command line Windows runs: each argument quoted as the C runtime parses it (a path with spaces in "")
        std::string commandLine(const Command& command);
        // vs_community.exe --add Microsoft.VisualStudio.Workload.NativeDesktop --passive
        Command installCommand(const std::filesystem::path& bootstrapper, const std::filesystem::path& workingDirectory);
        // The Community bootstrapper's URL (downloaded by the Install action)
        const char* bootstrapperUrl();
        // the documented exit codes: 0 updated, 3010 restart needed, 740 elevation refused, 1001 and 1618 another install
        // running, 1003 Visual Studio in use, 1641 restart started, 5007 blocked, 8001 ARM machine check, ... (others name
        // the code and the installer's log folder)
        std::string exitCodeMessage(int exitCode);
        bool exitCodeSucceeded(int exitCode);   // 0, 3010, 1641
        // Windows: runs the command (elevated when asked) and waits; its exit code, -1 with error when it did not run.
        // Elsewhere: -1, "Visual Studio runs only on Windows".
        int run(const Command& command, std::string& error);
        // Windows: vswhere and fillToolsets on this machine (empty elsewhere)
        std::vector<Instance> findInstances();
    }

    // ---- Xcode (S102 R8, R11, R19)

    namespace xcode {
        // "Xcode 26.1.1\nBuild version 17B100" -> "26.1.1"
        std::string parseXcodebuildVersion(const std::string& output);
        // `pkgutil --pkg-info=com.apple.pkg.CLTools_Executables`: "version: 26.1.0.0.1.1761104275" -> "26.1.0.0.1.1761104275"
        std::string parseCommandLineToolsVersion(const std::string& output);
        // target "macos": Xcode or the Command Line Tools at the floor; "ios": Xcode at the floor
        Probe check(const std::string& target, const std::string& xcodeVersion, const std::string& cltVersion,
                    const std::string& floor = "26.1.1");
        // xcode-select --install (no Apple ID; installs the newest release for that macOS)
        std::vector<std::string> installCommandLineToolsCommand();
        // macOS: xcodebuild -version and pkgutil on this machine ("" elsewhere or when missing)
        std::string findXcodeVersion();
        std::string findCommandLineToolsVersion();
    }

    // "28.2.13676358" < "28.2.13676359", "14.43" < "14.44.35207", "26.1" < "26.1.1"
    bool versionLess(const std::string& a, const std::string& b);

}
