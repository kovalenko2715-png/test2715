// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The prebuilt iOS player's Info.plist (docs/specs/S98-editor-tooling-gaps.md REQ-20, AC18): the
// staged Xcode project lists the orientations of Player > Resolution and Presentation, as a source
// export does, read from the repository's template. Text only: nothing here needs a Mac.

#include "support/TestTempDir.h"

#include "Exporter.h"
#include "platform/IosProject.h"
#include "util/PlatformRules.h"
#include "util/PngWriter.h"

#include "stb_image.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ios_template_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;


    const fs::path repo = JASPER_TEST_REPO_DIR;
    const fs::path templateDir = repo / "engine" / "platform" / "apple" / "ios" / "player-template";

    // the <string> items of a top-level array key, in order; nothing when the key is absent
    std::vector<std::string> arrayOf(const std::string& plist, const std::string& key) {
        std::vector<std::string> items;
        const size_t at = plist.find("<key>" + key + "</key>");
        if (at == std::string::npos) return items;
        const size_t end = plist.find("</array>", at);
        for (size_t pos = plist.find("<string>", at); pos < end; pos = plist.find("<string>", pos)) {
            pos += 8;
            items.push_back(plist.substr(pos, plist.find("</string>", pos) - pos));
        }
        return items;
    }

    // the boolean value of a top-level key ("" when absent)
    std::string boolOf(const std::string& plist, const std::string& key) {
        const size_t at = plist.find("<key>" + key + "</key>");
        if (at == std::string::npos) return {};
        const size_t value = plist.find('<', at + key.size() + 11);
        return plist.substr(value, plist.find('>', value) - value + 1);
    }

    // a runtime's ios/ with the repository's template and a stand-in framework
    fs::path fakeRuntime(const fs::path& dir) {
        const fs::path runtime = dir / "runtime" / "ios";
        fs::create_directories(runtime / "template");
        fs::copy(templateDir, runtime / "template", fs::copy_options::recursive);
        // as tools/players/ios_player.sh packs it
        fs::copy(repo / "engine" / "workspaces" / "xcode" / "Assets.xcassets", runtime / "template" / "Assets.xcassets", fs::copy_options::recursive);
        TestTempDir::write(runtime / "JasperEnginePlayer.xcframework" / "Info.plist", "x");
        return runtime;
    }

    uint8_t bits(std::initializer_list<ScreenOrientation> orientations) {
        uint8_t mask = 0;
        for (ScreenOrientation o : orientations) mask |= PlatformRules::orientationBit(o);
        return mask;
    }

}

namespace ios_template_test {

using namespace ios_template_test;

// red before REQ-20: the template's Portrait was what every prebuilt iOS build declared
TEST(IosTemplate, OrientationsFromPresentation) {
    TestTempDir dir("ios-template");
    platform::IosProjectSettings settings;
    settings.appName = "Game";
    settings.displayName = "Game";
    settings.bundleIdentifier = "com.example.game";
    settings.presentation.defaultOrientation = ScreenOrientation::AutoRotation;
    settings.presentation.allowedOrientations = bits({ScreenOrientation::LandscapeLeft, ScreenOrientation::LandscapeRight});
    settings.runtimeDir = fakeRuntime(dir.path());
    settings.projectDir = dir / "project";
    std::string error;
    ASSERT_TRUE(platform::stageIosProject(settings, error)) << error;
    const std::string plist = TestTempDir::read(settings.projectDir / "Info.plist");

    // Unity's Landscape Left is UIKit's LandscapeRight
    const std::vector<std::string> landscape = {"UIInterfaceOrientationLandscapeRight", "UIInterfaceOrientationLandscapeLeft"};
    EXPECT_EQ(arrayOf(plist, "UISupportedInterfaceOrientations"), landscape) << plist;
    EXPECT_EQ(arrayOf(plist, "UISupportedInterfaceOrientations~ipad"), landscape) << plist;
    EXPECT_EQ(boolOf(plist, "UIRequiresFullScreen"), "<true/>") << plist;
    // each key once: replaced, not added beside the template's
    EXPECT_EQ(plist.find("<key>UISupportedInterfaceOrientations</key>"), plist.rfind("<key>UISupportedInterfaceOrientations</key>"));
    EXPECT_EQ(plist.find("<key>UIRequiresFullScreen</key>"), plist.rfind("<key>UIRequiresFullScreen</key>"));
    // the markers are still filled
    EXPECT_EQ(plist.find("{{"), std::string::npos) << plist;
}

// red before the default app icon: a prebuilt game without an icon had none, and a transparent icon
// kept whatever colour its alpha 0 pixels had in its App Store icon. Now the template's default,
// and the project's flattened onto that default's background, in the slot the template names.
TEST(IosTemplate, AppIconDefaultAndOpaque) {
    TestTempDir dir("ios-template-icon");
    platform::IosProjectSettings settings;
    settings.appName = "Game";
    settings.displayName = "Game";
    settings.bundleIdentifier = "com.example.game";
    settings.runtimeDir = fakeRuntime(dir.path());
    auto staged = [&](const fs::path& project) {
        settings.projectDir = project;
        std::string error;
        EXPECT_TRUE(platform::stageIosProject(settings, error)) << error;
        const fs::path set = project / "Assets.xcassets" / "AppIcon.appiconset";
        EXPECT_NE(TestTempDir::read(set / "Contents.json").find("\"filename\" : \"AppIcon-iOS-1024.png\""), std::string::npos);
        int width = 0, height = 0, channels = 0;
        unsigned char* pixels = stbi_load((set / "AppIcon-iOS-1024.png").string().c_str(), &width, &height, &channels, 4);
        std::vector<unsigned char> rgba;
        if (pixels) rgba.assign(pixels, pixels + static_cast<size_t>(width) * height * 4);
        stbi_image_free(pixels);
        EXPECT_EQ(width, 1024);
        size_t transparent = 0;
        for (size_t i = 3; i < rgba.size(); i += 4) transparent += rgba[i] != 255;
        EXPECT_EQ(transparent, 0u);
        return rgba;
    };
    staged(dir / "default");

    // transparent white on the left, red on the right
    std::vector<unsigned char> icon(64 * 64 * 4);
    for (size_t i = 0; i < icon.size(); i += 4) {
        const bool left = (i / 4) % 64 < 32;
        icon[i] = left ? 255 : 200;
        icon[i + 1] = icon[i + 2] = left ? 255 : 40;
        icon[i + 3] = left ? 0 : 255;
    }
    ASSERT_TRUE(writePng(dir / "icon.png", 64, 64, 4, icon.data(), 64 * 4, io::Durability::Cache));
    settings.iconPng = dir / "icon.png";
    const std::vector<unsigned char> rgba = staged(dir / "project");
    ASSERT_EQ(rgba.size(), 1024u * 1024u * 4u);
    const size_t left = (512u * 1024u + 100u) * 4u, right = (512u * 1024u + 900u) * 4u;
    EXPECT_EQ(rgba[right], 200);
    for (int c = 0; c < 3; c++) EXPECT_EQ(rgba[left + c], 0x1a) << c;
}

// all four rotating: iPad multitasking may stay on; a fixed default lists that one alone
TEST(IosTemplate, AllFourAndFixedOrientations) {
    const std::string text = TestTempDir::read(templateDir / "Info.plist");
    platform::IosProjectSettings settings;
    settings.presentation.defaultOrientation = ScreenOrientation::AutoRotation;
    settings.presentation.allowedOrientations = PlatformRules::ALL_ORIENTATIONS;
    std::string plist = platform::fillIosInfoPlist(text, settings);
    EXPECT_EQ(arrayOf(plist, "UISupportedInterfaceOrientations").size(), 4u) << plist;
    EXPECT_EQ(boolOf(plist, "UIRequiresFullScreen"), "<false/>") << plist;

    settings.presentation.defaultOrientation = ScreenOrientation::Portrait;
    plist = platform::fillIosInfoPlist(text, settings);
    EXPECT_EQ(arrayOf(plist, "UISupportedInterfaceOrientations~ipad"), std::vector<std::string>{"UIInterfaceOrientationPortrait"}) << plist;
    EXPECT_EQ(boolOf(plist, "UIRequiresFullScreen"), "<true/>") << plist;
}

}  // namespace ios_template_test
