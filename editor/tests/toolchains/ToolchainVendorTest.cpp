// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The vendor toolchains the editor checks but does not pin (docs/specs/S102-prebuilt-engine-library.md R8, R19, R21,
// AC1, AC11), and the block a build shows: portable, so the Visual Studio rules are tested on every host and the
// Windows runner runs the same cases.

#include "support/TestTempDir.h"

#include "toolchains/Toolchains.h"
#include "util/FileUtils.h"

#include <gtest/gtest.h>

namespace toolchain_vendor_test {

namespace fs = std::filesystem;
namespace tc = jasperengine::editor::toolchains;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;

TEST(ToolchainBlock, OffersOneFixAndTheCommand) {
    tc::Probe ndk;
    ndk.tool = tc::ANDROID_NDK;
    ndk.displayName = "Android NDK r28c (28.2.13676358)";
    ndk.status = tc::Status::Missing;
    ndk.message = "Android NDK r28c (28.2.13676358) is not installed";
    ndk.action = tc::Action::Install;
    ndk.downloadBytes = 722261334;
    tc::Probe cmake = ndk;
    cmake.tool = tc::ANDROID_CMAKE;
    cmake.displayName = "CMake 3.22.1 (Android SDK)";
    cmake.downloadBytes = 22308647;
    tc::Probe ready;
    ready.tool = tc::JDK;
    ready.status = tc::Status::Ready;
    EXPECT_FALSE(tc::blockFor({ready}).has_value());
    const std::optional<tc::Block> block = tc::blockFor({ready, ndk, cmake});
    ASSERT_TRUE(block.has_value());
    EXPECT_EQ(block->fix, tc::Action::Install);
    EXPECT_EQ(block->fixLabel, "Install Android NDK r28c (28.2.13676358), CMake 3.22.1 (Android SDK) (710 MB)");
    EXPECT_EQ(block->next, "jasperengine-editor toolchains install android");
    EXPECT_EQ(block->tools, (std::vector<std::string>{tc::ANDROID_NDK, tc::ANDROID_CMAKE}));

    tc::Probe emsdk = ndk;
    emsdk.tool = tc::EMSDK;
    EXPECT_EQ(tc::blockFor({emsdk})->next, "jasperengine-editor toolchains install emsdk");
}

// ---------------------------------------------------------------- Visual Studio (S102 R21, AC11)

TEST(ToolchainVisualStudio, ParsesVswhereAndChecksTheToolsetFloor) {
    TestTempDir dir("toolchain-vs");
    const fs::path old = dir / "VS2022-17.13";
    const fs::path current = dir / "VS2022-17.14";
    fs::create_directories(old / "VC" / "Tools" / "MSVC" / "14.43.34808");
    fs::create_directories(current / "VC" / "Tools" / "MSVC" / "14.44.35207");
    fs::create_directories(current / "VC" / "Tools" / "MSVC" / "14.38.33130");
    const std::string json = "[{\"instanceId\": \"a\", \"installationPath\": \"" + old.generic_string() +
                             "\", \"installationVersion\": \"17.13.35919.96\", \"displayName\": \"Visual Studio Community 2022\"},"
                             " {\"instanceId\": \"b\", \"installationPath\": \"" + current.generic_string() +
                             "\", \"installationVersion\": \"17.14.36301.6\", \"displayName\": \"Visual Studio Professional 2022\"}]";
    std::vector<tc::vs::Instance> instances = tc::vs::parseVswhere(json);
    ASSERT_EQ(instances.size(), 2u);
    tc::vs::fillToolsets(instances);
    EXPECT_EQ(instances[0].toolset, "14.43.34808");
    EXPECT_EQ(instances[1].toolset, "14.44.35207");

    const tc::Probe ready = tc::vs::check(instances, "14.44");
    EXPECT_EQ(ready.status, tc::Status::Ready);
    EXPECT_EQ(ready.path, current);

    // only 14.43: blocked with R21's message and the Update action
    const tc::Probe tooOld = tc::vs::check({instances[0]}, "14.44");
    EXPECT_EQ(tooOld.status, tc::Status::TooOld);
    EXPECT_EQ(tooOld.action, tc::Action::UpdateVisualStudio);
    EXPECT_EQ(tooOld.message, "This C++ build needs Visual Studio 2022 17.14 or newer (found 17.13.35919.96 at " +
                                  FileUtils::pathToUtf8(instances[0].installationPath) + ")");
    EXPECT_EQ(tooOld.next, "jasperengine-editor toolchains install visual-studio");
    EXPECT_EQ(tc::blockFor({tooOld})->fixLabel, "Update Visual Studio");

    // none: Install Visual Studio
    const tc::Probe none = tc::vs::check(tc::vs::parseVswhere("[]"), "14.44");
    EXPECT_EQ(none.status, tc::Status::Missing);
    EXPECT_EQ(none.action, tc::Action::InstallVisualStudio);
    EXPECT_EQ(tc::blockFor({none})->fixLabel, "Install Visual Studio");
    EXPECT_TRUE(tc::vs::parseVswhere("not json").empty());
    EXPECT_EQ(tc::vs::vswhereArguments(), (std::vector<std::string>{"-products", "*", "-requires",
                                                                     "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-format", "json"}));
}

TEST(ToolchainVisualStudio, TheUpdateCommandIsR21sAndRunsOutsideTheInstallerFolder) {
    const fs::path installer = "C:\\Program Files (x86)\\Microsoft Visual Studio\\Installer\\setup.exe";
    const fs::path vs = "C:\\Program Files\\Microsoft Visual Studio\\2022\\Community";
    const fs::path work = "C:\\Users\\me\\AppData\\Local\\Temp\\jasperengine-vs-42";
    const tc::vs::Command update = tc::vs::updateCommand(installer, vs, work);
    EXPECT_EQ(update.argv, (std::vector<std::string>{installer.string(), "update", "--installPath", vs.string(), "--passive", "--norestart"}));
    EXPECT_TRUE(update.elevated);
    EXPECT_EQ(update.workingDirectory, work);
    EXPECT_EQ(tc::vs::commandLine(update),
              "\"C:\\Program Files (x86)\\Microsoft Visual Studio\\Installer\\setup.exe\" update --installPath "
              "\"C:\\Program Files\\Microsoft Visual Studio\\2022\\Community\" --passive --norestart");
    // a trailing backslash and a quote survive CommandLineToArgvW
    tc::vs::Command odd;
    odd.argv = {"a b\\", "say \"hi\""};
    EXPECT_EQ(tc::vs::commandLine(odd), "\"a b\\\\\" \"say \\\"hi\\\"\"");

    const tc::vs::Command install = tc::vs::installCommand("C:\\Temp\\vs_community.exe", work);
    EXPECT_EQ(install.argv, (std::vector<std::string>{"C:\\Temp\\vs_community.exe", "--add", "Microsoft.VisualStudio.Workload.NativeDesktop",
                                                      "--passive"}));
    EXPECT_EQ(tc::vs::installerPath().filename(), "setup.exe");
}

TEST(ToolchainVisualStudio, EveryDocumentedExitCodeHasItsMessage) {
    const std::vector<std::pair<int, std::string>> expected = {
        {0, "up to date"}, {3010, "restart Windows"}, {1641, "restarting"}, {740, "administrator rights were refused"},
        {1001, "Installer is already running"}, {1618, "another installation is running"}, {1003, "Visual Studio is in use"},
        {8006, "processes are running"}, {1602, "cancelled"}, {5004, "cancelled"}, {5003, "could not be downloaded"},
        {5005, "command line"}, {5007, "does not meet its requirements"}, {8001, "ARM"}, {8002, "precheck"},
        {8003, "out of support"}, {8004, "cannot be written"}, {8005, "did not verify"}, {8010, "not supported"},
        {-1073720687, "could not connect"}, {-1073741510, "closed before it finished"}, {1603, "(exit 1603)"}};
    for (const auto& [code, words] : expected) {
        SCOPED_TRACE(code);
        EXPECT_NE(tc::vs::exitCodeMessage(code).find(words), std::string::npos) << tc::vs::exitCodeMessage(code);
    }
    EXPECT_TRUE(tc::vs::exitCodeSucceeded(0));
    EXPECT_TRUE(tc::vs::exitCodeSucceeded(3010));
    EXPECT_FALSE(tc::vs::exitCodeSucceeded(740));
    EXPECT_FALSE(tc::vs::exitCodeSucceeded(1003));
#ifndef _WIN32
    std::string error;
    EXPECT_EQ(tc::vs::run(tc::vs::updateCommand("setup.exe", "C:\\VS", "C:\\Temp"), error), -1);
    EXPECT_NE(error.find("Windows only"), std::string::npos);
    EXPECT_EQ(tc::probe(tc::VISUAL_STUDIO).status, tc::Status::Unavailable);
#endif
}

// ---------------------------------------------------------------- Xcode (S102 R8, R11, R19)

TEST(ToolchainXcode, ParsesAndChecksTheFloorOfEachTarget) {
    EXPECT_EQ(tc::xcode::parseXcodebuildVersion("Xcode 26.1.1\nBuild version 17B100\n"), "26.1.1");
    EXPECT_EQ(tc::xcode::parseXcodebuildVersion("xcode-select: error: tool 'xcodebuild' requires Xcode"), "");
    EXPECT_EQ(tc::xcode::parseCommandLineToolsVersion("package-id: com.apple.pkg.CLTools_Executables\nversion: 26.1.0.0.1.1761104275\n"),
              "26.1.0.0.1.1761104275");

    EXPECT_EQ(tc::xcode::check("ios", "26.1.1", "", "26.1.1").status, tc::Status::Ready);
    EXPECT_EQ(tc::xcode::check("ios", "26.6", "", "26.1.1").status, tc::Status::Ready);
    const tc::Probe old = tc::xcode::check("ios", "26.0", "", "26.1.1");
    EXPECT_EQ(old.status, tc::Status::TooOld);
    EXPECT_EQ(old.action, tc::Action::InstallXcode);
    EXPECT_NE(old.message.find("found Xcode 26.0"), std::string::npos) << old.message;
    // a macOS game takes the Command Line Tools; iOS does not
    EXPECT_EQ(tc::xcode::check("macos", "", "26.1.1.0.1.1", "26.1.1").status, tc::Status::Ready);
    EXPECT_EQ(tc::xcode::check("ios", "", "26.1.1.0.1.1", "26.1.1").status, tc::Status::Missing);
    const tc::Probe clt = tc::xcode::check("macos", "", "26.0.0.0.1.1", "26.1.1");
    EXPECT_EQ(clt.status, tc::Status::TooOld);
    EXPECT_EQ(clt.action, tc::Action::InstallCommandLineTools);
    EXPECT_EQ(tc::blockFor({clt})->fixLabel, "Install Command Line Tools");
    EXPECT_EQ(tc::xcode::installCommandLineToolsCommand(), (std::vector<std::string>{"xcode-select", "--install"}));
    // an active older Xcode compiles with its own toolchain, even with newer Command Line Tools beside it (found on the
    // macOS runner: Xcode 16.4 selected, Command Line Tools 26.3 installed)
    const tc::Probe active = tc::xcode::check("macos", "16.4", "26.3.0.0.1.1771626560", "26.1.1");
    EXPECT_EQ(active.status, tc::Status::TooOld);
    EXPECT_NE(active.message.find("xcode-select -s /Library/Developer/CommandLineTools"), std::string::npos) << active.message;
    // an archive's recorded Xcode is the floor
    EXPECT_EQ(tc::xcode::check("ios", "26.6", "", "26.7").status, tc::Status::TooOld);
}

TEST(ToolchainVersions, CompareByNumbers) {
    EXPECT_TRUE(tc::versionLess("14.43.34808", "14.44"));
    EXPECT_FALSE(tc::versionLess("14.44.35207", "14.44"));
    EXPECT_TRUE(tc::versionLess("26.1", "26.1.1"));
    EXPECT_TRUE(tc::versionLess("28.1.13356709", "28.2.13676358"));
    EXPECT_FALSE(tc::versionLess("6.0.10", "6.0.9"));
}

}  // namespace toolchain_vendor_test
