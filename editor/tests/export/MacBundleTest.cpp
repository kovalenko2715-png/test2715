// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The prebuilt macOS bundle (mobile-shipping spec 6.6): the privacy manifest in
// Contents/Resources and the project's Info.plist entries, before the signature.

#include "support/ExporterTestAccess.h"
#include "support/TestTempDir.h"

#include "Exporter.h"
#include "Project.h"
#include "platform/MacBundle.h"

#include <gtest/gtest.h>

#include <fstream>
#include <iterator>

namespace MacBundleTest_cpp {

namespace fs = std::filesystem;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;

}  // namespace MacBundleTest_cpp

namespace mac_bundle_test {

    std::string readBundleFile(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

}

namespace MacBundleTest_cpp {

using namespace mac_bundle_test;

// red before mobile-shipping: the bundle had neither (the source export's Xcode app had the entries)
TEST(MacBundle, PrivacyManifestAndPlistEntries) {
    TestTempDir dir("mac-bundle");
    const fs::path bundle = dir / "Game.app";
    TestTempDir::write(bundle / "Contents/MacOS/jasperengine-player", "player");
    platform::MacBundleSettings settings;
    settings.bundleName = "Game";
    settings.executable = "Game";
    settings.bundleIdentifier = "com.example.game";
    settings.version = "1.0";
    settings.build = "1";
    settings.privacyManifest = "<plist version=\"1.0\"><dict/></plist>\n";
    NativePlistValue value;
    value.text = "Game Center friends";
    const std::map<std::string, NativePlistValue> entries = {{"NSGKFriendListUsageDescription", value}};
    settings.customizePlist = [&entries](std::string& plist) { Exporter::applyNativePlistEntries(plist, entries, ""); };
    std::vector<BuildWarning> warnings;
    std::string error;
    ASSERT_TRUE(platform::finishMacBundle(bundle, settings, warnings, error)) << error;
    EXPECT_EQ(readBundleFile(bundle / "Contents/Resources/PrivacyInfo.xcprivacy"), settings.privacyManifest);
    const std::string plist = readBundleFile(bundle / "Contents/Info.plist");
    EXPECT_NE(plist.find("<key>NSGKFriendListUsageDescription</key>\n\t<string>Game Center friends</string>"), std::string::npos) << plist;
    EXPECT_NE(plist.find("<key>CFBundleIdentifier</key>"), std::string::npos);
}

// Project Settings > Player > Allow Insecure HTTP reaches a prebuilt bundle's App Transport Security as the source
// export's Info.plist has it: local networking only, or arbitrary loads (red before: the bundle had none, so the
// setting did nothing)
TEST(MacBundle, PrebuiltTransportSecurityFollowsAllowInsecureHttp) {
    TestTempDir dir("mac-bundle-ats");
    TestTempDir::write(dir / "project" / "project.yaml", "name: MacGame\nassetsDir: assets\nluaDir: lua\n");
    TestTempDir::write(dir / "project" / "assets" / "readme.txt", "assets");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "project", false));
    for (const bool insecure : {false, true}) {
        project.getApplicationSettings().allowInsecureHttp = insecure;
        Exporter exporter;
        fs::path bundle;
        std::string error;
        ASSERT_TRUE(ExporterTestAccess::finalizeMacOS(exporter, &project, dir / (insecure ? "staging-insecure" : "staging"), bundle, error)) << error;
        const std::string plist = readBundleFile(bundle / "Contents/Info.plist");
        const std::string key = insecure ? "NSAllowsArbitraryLoads" : "NSAllowsLocalNetworking";
        EXPECT_NE(plist.find("<key>NSAppTransportSecurity</key>\n\t<dict>\n\t\t<key>" + key + "</key>\n\t\t<true/>\n\t</dict>"),
                  std::string::npos) << plist;
        EXPECT_EQ(plist.find("NSAllows"), plist.rfind("NSAllows")) << "one ATS key: " << plist;
    }
}

}  // namespace MacBundleTest_cpp

namespace MacBundleTest_cpp {

// a Developer ID signature gets a secure timestamp, which notarization requires (red before: the
// bundle was signed without one, and notarytool refused it); an ad hoc signature takes none
TEST(MacBundle, ADeveloperIdSignatureIsTimestamped) {
    const std::vector<std::string> developerId = platform::codesignArguments("codesign", "Developer ID Application: Example (TEAM123456)", "Game.app");
    EXPECT_EQ(developerId, (std::vector<std::string>{"codesign", "--force", "--deep", "--options", "runtime", "--timestamp", "--sign",
                                                     "Developer ID Application: Example (TEAM123456)", "Game.app"}));
    const std::vector<std::string> adHoc = platform::codesignArguments("codesign", "-", "Game.app");
    EXPECT_EQ(adHoc, (std::vector<std::string>{"codesign", "--force", "--deep", "--options", "runtime", "--sign", "-", "Game.app"}));
}

}  // namespace MacBundleTest_cpp

namespace MacBundleTest_cpp {

// a game that declares microphone use (Player > Microphone Usage Description) gets the usage string and
// the hardened runtime's audio-input entitlement; one that does not gets neither
// (docs/specs/microphone-capture.md R17, AC10)
TEST(MacBundle, TheMicrophoneIsDeclaredOnlyWhenTheProjectUsesIt) {
    const std::vector<std::string> signedWith = platform::codesignArguments("codesign", "-", "Game.app", ".Game.entitlements");
    EXPECT_EQ(signedWith, (std::vector<std::string>{"codesign", "--force", "--deep", "--options", "runtime", "--entitlements",
                                                    ".Game.entitlements", "--sign", "-", "Game.app"}));
    const std::string entitlements = platform::microphoneEntitlements();
    EXPECT_NE(entitlements.find("<key>com.apple.security.device.audio-input</key>\n\t<true/>"), std::string::npos) << entitlements;

    for (const std::string usage : {"", "The pet repeats what you say."}) {
        TestTempDir dir(usage.empty() ? "mac-bundle-no-microphone" : "mac-bundle-microphone");
        const fs::path bundle = dir / "Game.app";
        TestTempDir::write(bundle / "Contents/MacOS/jasperengine-player", "player");
        platform::MacBundleSettings settings;
        settings.bundleName = "Game";
        settings.executable = "Game";
        settings.bundleIdentifier = "com.example.game";
        settings.customizePlist = [usage](std::string& plist) { Exporter::applyMicrophoneUsage(plist, usage); };
        std::vector<BuildWarning> warnings;
        std::string error;
        ASSERT_TRUE(platform::finishMacBundle(bundle, settings, warnings, error)) << error;
        const std::string plist = readBundleFile(bundle / "Contents/Info.plist");
        const size_t key = plist.find("<key>NSMicrophoneUsageDescription</key>");
        if (usage.empty()) {
            EXPECT_EQ(key, std::string::npos) << plist;
        } else {
            EXPECT_NE(plist.find("<key>NSMicrophoneUsageDescription</key>\n\t<string>The pet repeats what you say.</string>"), std::string::npos) << plist;
        }
        EXPECT_FALSE(fs::exists(dir / ".Game.entitlements")) << "nothing beside the bundle";
    }
}

// the entitlement in an entitlements plist of any indentation: added once, taken out again
TEST(MacBundle, TheMicrophoneEntitlementComesAndGoes) {
    const std::string spaces = "<plist version=\"1.0\">\n<dict>\n    <key>com.apple.security.app-sandbox</key>\n    <true/>\n</dict>\n</plist>\n";
    const std::string with = Exporter::applyMicrophoneEntitlement(spaces, true);
    EXPECT_NE(with.find("com.apple.security.device.audio-input"), std::string::npos) << with;
    EXPECT_EQ(Exporter::applyMicrophoneEntitlement(with, true), with) << "once";
    const std::string indented = std::string(with).insert(with.find("\t<key>com.apple.security.device.audio-input"), "  ");
    EXPECT_EQ(Exporter::applyMicrophoneEntitlement(indented, false), spaces);
    EXPECT_EQ(Exporter::applyMicrophoneEntitlement(with, false), spaces);
}

}  // namespace MacBundleTest_cpp
