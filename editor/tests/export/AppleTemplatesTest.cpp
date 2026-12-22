// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The Apple build templates as the repository holds them (mobile-shipping spec 6.1, 6.6, 4.4):
// deployment targets, the engine frameworks of the CMake iOS app, the privacy manifest in every
// app bundle, no Google Mobile Ads left, the default app icon in every AppIcon slot. Read as text
// and images: nothing here needs a Mac.

#include "support/ExporterTestAccess.h"
#include "support/TestTempDir.h"

#include "Exporter.h"
#include "Project.h"
#include "util/PngWriter.h"

#include "stb_image.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>

namespace AppleTemplatesTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine::editor;

}  // namespace AppleTemplatesTest_cpp

namespace apple_templates_test {

    const fs::path repo = JASPER_TEST_REPO_DIR;

    std::string readTemplateFile(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // the text of the standalone project's `if(<condition>)` block of engine/CMakeLists.txt (at
    // its indentation, not an elseif), to its endif()
    std::string cmakeBlock(const std::string& text, const std::string& condition) {
        const size_t line = text.find("\n    if(" + condition + ")");
        if (line == std::string::npos) return {};
        const size_t start = line + 5;
        int depth = 0;
        size_t pos = start;
        const std::regex token(R"(\b(if|endif)\s*\()");
        for (std::sregex_iterator it(text.begin() + static_cast<long>(start), text.end(), token), end; it != end; ++it) {
            pos = start + static_cast<size_t>(it->position());
            depth += (*it)[1] == "if" ? 1 : -1;
            if (depth == 0) return text.substr(start, pos - start);
        }
        return text.substr(start);
    }

    struct AppleIconImage {
        int width = 0, height = 0;
        std::vector<unsigned char> rgba;
        const unsigned char* at(int x, int y) const { return &rgba[(static_cast<size_t>(y) * width + x) * 4]; }
    };

    AppleIconImage readAppleIcon(const fs::path& file) {
        AppleIconImage image;
        int channels = 0;
        unsigned char* pixels = stbi_load(file.string().c_str(), &image.width, &image.height, &channels, 4);
        if (pixels) {
            image.rgba.assign(pixels, pixels + static_cast<size_t>(image.width) * image.height * 4);
            stbi_image_free(pixels);
        }
        return image;
    }

    // the files of every PBXResourcesBuildPhase of a target, by the build files' comments
    std::string resourcesOf(const std::string& pbx, const std::string& target) {
        const size_t name = pbx.find("\t\t\tname = " + (target.find(' ') != std::string::npos ? "\"" + target + "\"" : target) + ";\n");
        if (name == std::string::npos) return {};
        const size_t objectStart = pbx.rfind("\n\t\t", pbx.rfind("isa = PBXNativeTarget;", name));
        const std::string object = pbx.substr(objectStart, name - objectStart);
        std::string files;
        const std::regex phaseId(R"(([0-9A-F]{24}) /\* Resources \*/)");
        for (std::sregex_iterator it(object.begin(), object.end(), phaseId), end; it != end; ++it) {
            const size_t phase = pbx.find("\t\t" + (*it)[1].str() + " /* Resources */ = {");
            if (phase == std::string::npos) continue;
            files += pbx.substr(phase, pbx.find("\t\t};", phase) - phase);
        }
        return files;
    }

}

namespace AppleTemplatesTest_cpp {

using namespace apple_templates_test;

// red before mobile-shipping: the zstd targets kept iOS 13.0 and macOS 10.15 (Doriax 9b95b353b)
TEST(AppleTemplates, XcodeDeploymentTargetsAreTheMinimums) {
    for (const char* file : {"engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj",
                             "engine/platform/apple/ios/player-template/JasperEnginePlayer.xcodeproj/project.pbxproj"}) {
        const std::string pbx = readTemplateFile(repo / file);
        ASSERT_FALSE(pbx.empty()) << file;
        const std::regex target(R"((IPHONEOS|MACOSX)_DEPLOYMENT_TARGET = ([0-9.]+);)");
        int count = 0;
        for (std::sregex_iterator it(pbx.begin(), pbx.end(), target), end; it != end; ++it, ++count) {
            EXPECT_EQ((*it)[2].str(), (*it)[1] == "IPHONEOS" ? "15.0" : "12.0") << file << ": " << it->str();
        }
        EXPECT_GT(count, 0) << file;
    }
}

// red before mobile-shipping: the CMake iOS app linked GameController only, and miniaudio's
// AudioUnit calls had no AudioToolbox (Doriax 458bad1a3)
TEST(AppleTemplates, CMakeIosLinksTheEngineFrameworks) {
    const std::string cmake = readTemplateFile(repo / "engine/CMakeLists.txt");
    const std::string ios = cmakeBlock(cmake, "CMAKE_SYSTEM_NAME STREQUAL \"iOS\"");
    ASSERT_FALSE(ios.empty());
    for (const std::string& framework : Exporter::appleEngineFrameworks(true)) {
        EXPECT_NE(ios.find("\"-framework " + framework + "\""), std::string::npos) << framework;
    }
}

// red before mobile-shipping: no Apple app bundle had a privacy manifest
TEST(AppleTemplates, EveryAppleBundleShipsThePrivacyManifest) {
    const std::string workspace = readTemplateFile(repo / "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj");
    EXPECT_NE(resourcesOf(workspace, "JasperEngine iOS").find("PrivacyInfo.xcprivacy in Resources"), std::string::npos);
    EXPECT_NE(resourcesOf(workspace, "JasperEngine macOS").find("PrivacyInfo.xcprivacy in Resources"), std::string::npos);
    EXPECT_NE(workspace.find("path = ios/PrivacyInfo.xcprivacy;"), std::string::npos);
    EXPECT_NE(workspace.find("path = macos/PrivacyInfo.xcprivacy;"), std::string::npos);
    const std::string player = readTemplateFile(repo / "engine/platform/apple/ios/player-template/JasperEnginePlayer.xcodeproj/project.pbxproj");
    EXPECT_NE(resourcesOf(player, "JasperEnginePlayer").find("PrivacyInfo.xcprivacy in Resources"), std::string::npos);

    const std::string cmake = readTemplateFile(repo / "engine/CMakeLists.txt");
    const std::string ios = cmakeBlock(cmake, "CMAKE_SYSTEM_NAME STREQUAL \"iOS\"");
    EXPECT_NE(ios.find("workspaces/xcode/ios/PrivacyInfo.xcprivacy"), std::string::npos);
    const std::string mac = cmakeBlock(cmake, "CMAKE_SYSTEM_NAME STREQUAL \"Darwin\"");
    // the Xcode-generator app and the prebuilt player's bundle
    size_t count = 0;
    for (size_t at = mac.find("workspaces/xcode/macos/PrivacyInfo.xcprivacy"); at != std::string::npos;
         at = mac.find("workspaces/xcode/macos/PrivacyInfo.xcprivacy", at + 1)) {
        count++;
    }
    EXPECT_EQ(count, 2u);
    EXPECT_NE(readTemplateFile(repo / "tools/players/ios_player.sh").find("include/"), std::string::npos) << "the template gets JasperNative.h";
}

// red before mobile-shipping: the templates linked and declared Google Mobile Ads (owner decision
// 2026-11-04: built-in AdMob retired; ads go through the native bridge). Every source and
// template file below engine/ and editor/ (spec 10.1); only the tests that assert the absence
// name it.
TEST(AppleTemplates, NoAdMobLeft) {
    const std::set<std::string> allowed = {"editor/tests/export/AppleTemplatesTest.cpp", "editor/tests/export/BuildMethodTest.cpp"};
    const std::set<std::string> textExtensions = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl", ".m", ".mm", ".swift", ".java", ".kt",
                                                  ".gradle", ".pro", ".properties", ".xml", ".plist", ".pbxproj", ".xcprivacy",
                                                  ".entitlements", ".cmake", ".txt", ".in", ".py", ".sh", ".md", ".yaml", ".yml",
                                                  ".json", ".lua", ".js", ".html"};
    const char* const needles[] = {"admob", "googlemobileads", "gadapplicationidentifier", "play-services-ads"};
    size_t scanned = 0;
    for (const char* top : {"engine", "editor"}) {
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(repo / top, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!textExtensions.count(ext)) continue;
            const std::string relative = it->path().lexically_relative(repo).generic_string();
            if (allowed.count(relative)) continue;
            std::string text = readTemplateFile(it->path());
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            scanned++;
            for (const char* needle : needles) EXPECT_EQ(text.find(needle), std::string::npos) << relative << ": " << needle;
        }
        ASSERT_FALSE(ec) << top << ": " << ec.message();
    }
    EXPECT_GT(scanned, 1000u) << "the walk found the sources";
    // the templates' ad network list went with the SDK
    const std::regex adNetworks(R"(SKAdNetworkItems|GADApplicationIdentifier)");
    for (const char* file : {"engine/workspaces/xcode/ios/Info.plist", "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj",
                             "engine/workspaces/androidstudio/app/src/main/AndroidManifest.xml"}) {
        const std::string text = readTemplateFile(repo / file);
        ASSERT_FALSE(text.empty()) << file;
        EXPECT_FALSE(std::regex_search(text, adNetworks)) << file;
    }
    EXPECT_FALSE(fs::exists(repo / "engine/platform/apple/GoogleMobileAdsSdkiOS-10.14.0"));
    EXPECT_FALSE(fs::exists(repo / "engine/platform/android/java-admob"));
}

// red before the default app icon: the template's AppIcon set had no image, so an iOS or macOS game
// without ios.icon / macos.icon had none. Every slot holds the logo at its size, the iOS App Store
// one opaque (Apple rejects alpha there); the prebuilt macOS player's bundle has it as AppIcon.icns
TEST(AppleTemplates, AppIconSetHasTheDefaultInEverySlot) {
    const fs::path set = repo / "engine/workspaces/xcode/Assets.xcassets/AppIcon.appiconset";
    const std::string contents = readTemplateFile(set / "Contents.json");
    const std::regex slot(R"re("filename" : "([^"]+)",\s*"idiom" : "[a-z]+",\s*(?:"platform" : "([a-z]+)",\s*)?(?:"scale" : "([0-9])x",\s*)?"size" : "([0-9]+)x[0-9]+")re");
    size_t slots = 0;
    for (std::sregex_iterator it(contents.begin(), contents.end(), slot), end; it != end; ++it) {
        const std::smatch& m = *it;
        slots++;
        const int pixels = std::stoi(m[4].str()) * (m[3].matched ? std::stoi(m[3].str()) : 1);
        const AppleIconImage image = readAppleIcon(set / m[1].str());
        EXPECT_EQ(image.width, pixels) << m[1];
        EXPECT_EQ(image.height, pixels) << m[1];
        if (m[2] == "ios") {
            size_t transparent = 0;
            for (size_t i = 3; i < image.rgba.size(); i += 4) transparent += image.rgba[i] != 255;
            EXPECT_EQ(transparent, 0u) << m[1];
        }
    }
    EXPECT_EQ(slots, 11u) << contents;
    EXPECT_EQ(readTemplateFile(repo / "engine/workspaces/xcode/macos/AppIcon.icns").substr(0, 4), "icns");
    const std::string mac = cmakeBlock(readTemplateFile(repo / "engine/CMakeLists.txt"), "CMAKE_SYSTEM_NAME STREQUAL \"Darwin\"");
    EXPECT_NE(mac.find("workspaces/xcode/macos/AppIcon.icns"), std::string::npos);
}

// A project's icon replaces its own platform's slots and the other keeps the default (red before:
// setting one left the other platform without an icon); the iOS one is flattened onto the default's
// background, as the App Store takes no alpha (red before: a transparent pixel stayed transparent)
TEST(AppleTemplates, ProjectIconReplacesItsOwnSlots) {
    jasperengine::test::TestTempDir dir("apple-app-icon");
    const fs::path set = dir / "AppIcon.appiconset";
    fs::copy(repo / "engine/workspaces/xcode/Assets.xcassets/AppIcon.appiconset", set, fs::copy_options::recursive);
    fs::create_directories(dir / "game" / "assets");
    std::ofstream(dir / "game" / "project.yaml") << "name: IconGame\nassetsDir: assets\nluaDir: assets\n";
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "game", false));
    // red on the right, transparent white on the left
    std::vector<unsigned char> pixels(64 * 64 * 4);
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const bool left = (i / 4) % 64 < 32;
        pixels[i] = left ? 255 : 200;
        pixels[i + 1] = pixels[i + 2] = left ? 255 : 40;
        pixels[i + 3] = left ? 0 : 255;
    }
    ASSERT_TRUE(writePng(dir / "game" / "icon.png", 64, 64, 4, pixels.data(), 64 * 4, jasperengine::io::Durability::Cache));
    const std::string iosDefault = readTemplateFile(set / "AppIcon-iOS-1024.png");

    project.getMacOSProjectSettings().icon = "icon.png";
    Exporter exporter;
    std::string error;
    ASSERT_TRUE(ExporterTestAccess::writeAppleAppIcon(exporter, &project, set, error)) << error;
    EXPECT_EQ(readTemplateFile(set / "AppIcon-iOS-1024.png"), iosDefault) << "iOS keeps the default";
    const AppleIconImage mac = readAppleIcon(set / "AppIcon-mac-512@2x.png");
    ASSERT_EQ(mac.width, 1024);
    EXPECT_EQ(mac.at(900, 512)[0], 200);
    EXPECT_EQ(mac.at(100, 512)[3], 0) << "a macOS icon keeps its transparency";

    project.getIOSProjectSettings().icon = "icon.png";
    ASSERT_TRUE(ExporterTestAccess::writeAppleAppIcon(exporter, &project, set, error)) << error;
    const AppleIconImage ios = readAppleIcon(set / "AppIcon-iOS-1024.png");
    ASSERT_EQ(ios.width, 1024);
    EXPECT_EQ(ios.at(900, 512)[0], 200);
    for (int c = 0; c < 3; c++) EXPECT_EQ(ios.at(100, 512)[c], 0x1a) << c;
    EXPECT_EQ(ios.at(100, 512)[3], 255);
}

// A game without Lua scripts exports no project/lua, which both apps' Resources copy: xcodebuild
// failed the copy ("lstat .../project/lua: No such file", S102 AC3's iOS leg on cpp-cube). The
// export makes it, empty (red before)
TEST(AppleTemplates, TheXcodeWorkspaceOfAGameWithoutLuaHasItsLuaFolder) {
    jasperengine::test::TestTempDir dir("apple-no-lua");
    fs::create_directories(dir / "game" / "assets");
    std::ofstream(dir / "game" / "project.yaml") << "name: NoLua\nassetsDir: assets\nluaDir: assets\n";
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "game", false));
    const fs::path target = dir / "export";
    fs::create_directories(target / "workspaces");
    fs::copy(repo / "engine/workspaces/xcode", target / "workspaces" / "xcode", fs::copy_options::recursive);
    fs::create_directories(target / "project" / "assets");
    const std::string pbx = readTemplateFile(target / "workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj");
    for (const char* app : {"JasperEngine iOS", "JasperEngine macOS"})
        EXPECT_NE(resourcesOf(pbx, app).find("/* lua in Resources */"), std::string::npos) << app;

    Exporter exporter;
    std::string error;
    ASSERT_TRUE(ExporterTestAccess::writeAppleProjectSettings(exporter, &project, target, error)) << error;
    ASSERT_TRUE(fs::is_directory(target / "project" / "lua"));
    EXPECT_TRUE(fs::is_empty(target / "project" / "lua"));
}

// Doriax 323fc511e: the engine API sync walks no SDK bundle (none is vendored now; a guard)
TEST(AppleTemplates, EngineApiSyncSkipsSdkBundles) {
    EXPECT_TRUE(Project::isEngineApiSkippedDir("engine/platform/apple/Sdk.xcframework"));
    EXPECT_TRUE(Project::isEngineApiSkippedDir("engine/platform/apple/Sdk.framework"));
    EXPECT_TRUE(Project::isEngineApiSkippedDir("engine/platform/apple/Res.BUNDLE"));
    EXPECT_FALSE(Project::isEngineApiSkippedDir("engine/core"));
    EXPECT_FALSE(Project::isEngineApiSkippedDir("engine/core/framework"));
}

// review finding 5: a Development Build compiled through the Xcode workspace has the remote console
// (RemoteConsole.cpp in both engine targets, JASPERENGINE_REMOTE_CONSOLE=1 defined); a release build
// defines nothing, so the source compiles to nothing (console-variables-and-remote-console D6)
TEST(AppleTemplates, DevelopmentXcodeBuildsHaveTheRemoteConsole) {
    const std::string templatePbx = readTemplateFile(repo / "engine/workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj");
    EXPECT_NE(templatePbx.find("RemoteConsole.cpp in Sources"), std::string::npos) << "listed in the engine targets";
    for (const bool development : {false, true}) {
        jasperengine::test::TestTempDir dir(development ? "apple-remote-console-dev" : "apple-remote-console-release");
        fs::create_directories(dir / "game" / "assets");
        std::ofstream(dir / "game" / "project.yaml") << "name: Remote\nassetsDir: assets\nluaDir: assets\n";
        Project project;
        project.setSkipProjectLock(true);
        ASSERT_TRUE(project.loadProject(dir / "game", false));
        const fs::path target = dir / "export";
        fs::create_directories(target / "workspaces");
        fs::copy(repo / "engine/workspaces/xcode", target / "workspaces" / "xcode", fs::copy_options::recursive);
        fs::create_directories(target / "project" / "assets");
        Exporter exporter;
        std::string error;
        ASSERT_TRUE(ExporterTestAccess::writeAppleProjectSettings(exporter, &project, target, error, development)) << error;
        const std::string pbx = readTemplateFile(target / "workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj");
        EXPECT_EQ(pbx.find("\"JASPERENGINE_REMOTE_CONSOLE=1\"") != std::string::npos, development) << (development ? "development" : "release");
    }
}

// Player > Microphone Usage Description: a game that declares microphone use gets the usage string in
// both apps' Info.plist, the macOS App Sandbox's audio-input entitlement and the iOS session bridge
// compiled in its iOS app; an undeclared one gets none of them, also after a declared export in the
// same folder (docs/specs/microphone-capture.md R17-R19, AC10)
TEST(AppleTemplates, TheXcodeWorkspaceDeclaresTheMicrophoneOnlyWhenTheGameUsesIt) {
    jasperengine::test::TestTempDir dir("apple-microphone");
    fs::create_directories(dir / "game" / "assets");
    std::ofstream(dir / "game" / "project.yaml") << "name: Pet\nassetsDir: assets\nluaDir: assets\n";
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "game", false));
    const fs::path target = dir / "export";
    fs::create_directories(target / "workspaces");
    fs::copy(repo / "engine/workspaces/xcode", target / "workspaces" / "xcode", fs::copy_options::recursive);
    fs::create_directories(target / "project" / "assets");
    fs::create_directories(target / "platform" / "apple" / "macos");
    fs::copy_file(repo / "engine/platform/apple/macos/JasperEngine_macOS.entitlements", target / "platform/apple/macos/JasperEngine_macOS.entitlements");
    const fs::path bridge = target / "project" / "plugins" / "native" / "ios" / Exporter::MICROPHONE_SESSION_FILE;

    for (const std::string usage : {"The pet repeats what you say.", ""}) {
        project.getApplicationSettings().microphoneUsageDescription = usage;
        fs::copy(repo / "engine/workspaces/xcode", target / "workspaces" / "xcode", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        Exporter exporter;
        std::string error;
        ASSERT_TRUE(ExporterTestAccess::writeAppleProjectSettings(exporter, &project, target, error)) << error;
        const bool declared = !usage.empty();
        for (const char* plistFile : {"workspaces/xcode/ios/Info.plist", "workspaces/xcode/macos/Info.plist"}) {
            const std::string plist = readTemplateFile(target / plistFile);
            EXPECT_EQ(plist.find("<key>NSMicrophoneUsageDescription</key>\n\t<string>The pet repeats what you say.</string>") != std::string::npos,
                      declared) << plistFile << "\n" << plist;
            if (!declared) {
                EXPECT_EQ(plist.find("NSMicrophoneUsageDescription"), std::string::npos) << plistFile;
            }
        }
        const std::string entitlements = readTemplateFile(target / "platform/apple/macos/JasperEngine_macOS.entitlements");
        EXPECT_EQ(entitlements.find("com.apple.security.device.audio-input") != std::string::npos, declared) << entitlements;
        EXPECT_NE(entitlements.find("com.apple.security.app-sandbox"), std::string::npos);
        EXPECT_EQ(fs::exists(bridge), declared);
        const std::string pbx = readTemplateFile(target / "workspaces/xcode/JasperEngine.xcodeproj/project.pbxproj");
        EXPECT_EQ(pbx.find(std::string(Exporter::MICROPHONE_SESSION_FILE) + " in Sources") != std::string::npos, declared);
        if (declared) {
            EXPECT_EQ(readTemplateFile(bridge), Exporter::microphoneSessionSource());
            EXPECT_EQ(Exporter::microphoneSessionSource(), readTemplateFile(repo / "engine/platform/apple/ios/MicrophoneSessionIOS.m"))
                << "the editor carries the repository's bridge";
        }
    }
}

// the prebuilt iOS player: the same, in its staged project (the runtime links no microphone API)
TEST(AppleTemplates, TheIosPlayerDeclaresTheMicrophoneOnlyWhenTheGameUsesIt) {
    for (const std::string usage : {"", "The pet repeats what you say."}) {
        jasperengine::test::TestTempDir dir(usage.empty() ? "ios-player-no-microphone" : "ios-player-microphone");
        fs::create_directories(dir / "game" / "assets");
        std::ofstream(dir / "game" / "project.yaml") << "name: Pet\nassetsDir: assets\nluaDir: assets\n";
        Project project;
        project.setSkipProjectLock(true);
        ASSERT_TRUE(project.loadProject(dir / "game", false));
        project.getApplicationSettings().microphoneUsageDescription = usage;
        const fs::path staged = dir / "staged";
        fs::create_directories(staged);
        fs::copy(repo / "engine/platform/apple/ios/player-template", staged, fs::copy_options::recursive);
        Exporter exporter;
        std::string error;
        ASSERT_TRUE(ExporterTestAccess::addNativeToIosPlayer(exporter, &project, staged, error)) << error;
        const bool declared = !usage.empty();
        const std::string plist = readTemplateFile(staged / "Info.plist");
        EXPECT_EQ(plist.find("NSMicrophoneUsageDescription") != std::string::npos, declared) << plist;
        EXPECT_EQ(fs::exists(staged / "plugins" / "native" / "ios" / Exporter::MICROPHONE_SESSION_FILE), declared);
        const std::string pbx = readTemplateFile(staged / "JasperEnginePlayer.xcodeproj" / "project.pbxproj");
        EXPECT_EQ(pbx.find(std::string(Exporter::MICROPHONE_SESSION_FILE) + " in Sources") != std::string::npos, declared);
    }
}

}  // namespace AppleTemplatesTest_cpp
