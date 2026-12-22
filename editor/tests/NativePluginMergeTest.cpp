// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Drop-in native plugins (docs/specs/S103-android-compile-in-editor.md R19-R23, AC10-AC12): the
// plugin.yaml reader, the merge into the effective native settings with its conflict rules, the
// per-project values and the Android template fingerprint's inputs.

#include "util/NativePluginMerge.h"
#include "util/NativePlugins.h"
#include "TempDir.h"

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

namespace NativePluginMergeTest_cpp {

using jasperengine::editor::NativePlistValue;
namespace NPM = jasperengine::editor::NativePluginMerge;
namespace fs = std::filesystem;

namespace {

    NPM::Plugin plugin(const std::string& name, const std::string& yaml) {
        NPM::Plugin p;
        p.name = name;
        std::string error;
        EXPECT_TRUE(NPM::parseManifest(yaml, "plugins/native/" + name + "/plugin.yaml", name, p.manifest, p.warnings, error)) << error;
        p.platforms = {"android", "ios", "macos", "web"};
        return p;
    }

    bool contains(const std::string& text, const std::string& part) {
        return text.find(part) != std::string::npos;
    }

    void write(const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    }

    class NativePluginMerge : public ::testing::Test {
    protected:
        jasperengine::test::TempDir temp;
        fs::path root;
        void SetUp() override {
            root = temp.path();
            fs::create_directories(root / "plugins" / "native");
        }
    };

}

TEST_F(NativePluginMerge, MavenVersionConflictNamesBothPluginsAndVersions) {
    const NPM::Effective e = NPM::merge({}, {plugin("AdsKit", "android: {gradle_dependencies: [\"com.example.ads:adskit:24.1.0\"]}"),
                                            plugin("Mediation", "android: {gradle_dependencies: [\"com.example.ads:adskit:23.6.0\"]}")});
    ASSERT_EQ(e.conflicts.size(), 1u);
    EXPECT_TRUE(contains(e.conflicts[0].message, "AdsKit wants com.example.ads:adskit:24.1.0, Mediation wants 23.6.0"))
        << e.conflicts[0].message;
    EXPECT_TRUE(contains(e.errorFor("android"), "Mediation wants 23.6.0"));
    EXPECT_EQ(e.errorFor("ios"), "") << "an Android conflict fails Android builds only";
    EXPECT_NE(e.errorFor("all"), "") << "Export as project writes the Android project too";
}

TEST_F(NativePluginMerge, ProjectPinResolvesAVersionConflictWithANote) {
    NPM::ProjectInput project;
    project.android.gradleDependencies = {"com.example.ads:adskit:24.2.0"};
    const NPM::Effective e = NPM::merge(project, {plugin("AdsKit", "android: {gradle_dependencies: [\"com.example.ads:adskit:24.1.0\"]}"),
                                                 plugin("Mediation", "android: {gradle_dependencies: [\"com.example.ads:adskit:23.6.0\"]}")});
    EXPECT_TRUE(e.conflicts.empty());
    EXPECT_EQ(e.android.gradleDependencies, (std::vector<std::string>{"com.example.ads:adskit:24.2.0"}));
    ASSERT_EQ(e.notes.size(), 2u);
    EXPECT_TRUE(contains(e.notes[0], "overrides AdsKit's 24.1.0")) << e.notes[0];
    EXPECT_EQ(e.errorFor("android"), "");
}

TEST_F(NativePluginMerge, SameCoordinateAndVersionFromTwoPluginsIsOneEntry) {
    const NPM::Effective e = NPM::merge({}, {plugin("A", "android: {gradle_dependencies: [\"g:n:1.0\", \"implementation platform('g:bom:2')\"]}"),
                                            plugin("B", "android: {gradle_dependencies: [\"g:n:1.0\", \"implementation platform('g:bom:2')\"]}")});
    EXPECT_TRUE(e.conflicts.empty());
    EXPECT_EQ(e.android.gradleDependencies, (std::vector<std::string>{"g:n:1.0", "implementation platform('g:bom:2')"}));
    bool found = false;
    for (const NPM::Item& item : e.items) {
        if (item.key == "android.gradle_dependencies" && item.value == "g:n:1.0") {
            found = true;
            EXPECT_EQ(item.from, (std::vector<std::string>{"A", "B"}));
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(NativePluginMerge, KeyedEntriesPodsPackagesAndFragmentsConflictNamingBothPlugins) {
    struct Case {
        const char* what;
        std::string a, b, key;
    };
    const std::vector<Case> cases = {
        {"gradle_properties", "android: {gradle_properties: [\"android.useAndroidX=true\"]}", "android: {gradle_properties: [\"android.useAndroidX=false\"]}",
         "android.gradle_properties"},
        {"plist key", "ios: {plist_entries: {AdsKitAppIdentifier: a}}", "ios: {plist_entries: {AdsKitAppIdentifier: b}}", "ios.plist_entries"},
        {"meta-data", "android: {manifest_application_xml: '<meta-data android:name=\"k\" android:value=\"1\"/>'}",
         "android: {manifest_application_xml: '<meta-data android:name=\"k\" android:value=\"2\"/>'}", "android.manifest_application_xml"},
        {"pod", "ios: {cocoapods: [{name: Ads, version: '12.0'}]}", "ios: {cocoapods: [{name: Ads, version: '11.0'}]}", "ios.cocoapods"},
        {"swift package", "ios: {swift_packages: [{url: 'https://x/p', version: 4.0.0}]}", "ios: {swift_packages: [{url: 'https://x/p', version: 5.0.0}]}",
         "ios.swift_packages"},
        {"plist xml key", "ios: {plist_xml: '<key>K</key><string>1</string>'}", "ios: {plist_xml: '<key>K</key><string>2</string>'}", "ios.plist_xml"},
    };
    for (const Case& c : cases) {
        const NPM::Effective e = NPM::merge({}, {plugin("Alpha", c.a), plugin("Beta", c.b)});
        ASSERT_EQ(e.conflicts.size(), 1u) << c.what;
        EXPECT_EQ(e.conflicts[0].key, c.key) << c.what;
        EXPECT_EQ(e.conflicts[0].plugins, (std::vector<std::string>{"Alpha", "Beta"})) << c.what;
        EXPECT_TRUE(contains(e.conflicts[0].message, "Alpha") && contains(e.conflicts[0].message, "Beta")) << c.what << ": " << e.conflicts[0].message;
        // the same entry twice merges
        const NPM::Effective same = NPM::merge({}, {plugin("Alpha", c.a), plugin("Beta", c.a)});
        EXPECT_TRUE(same.conflicts.empty()) << c.what;
    }
    // an identical <meta-data> of a second plugin is dropped: the manifest merger refuses duplicates
    const std::string meta = "android: {manifest_application_xml: '<meta-data android:name=\"k\" android:value=\"1\"/>'}";
    const NPM::Effective twice = NPM::merge({}, {plugin("Alpha", meta), plugin("Beta", meta)});
    EXPECT_EQ(twice.android.manifestApplicationXml, "<meta-data android:name=\"k\" android:value=\"1\"/>");
    // a project-wide plist value wins with a note
    NPM::ProjectInput project;
    NativePlistValue value;
    value.text = "mine";
    project.ios.plistEntries["AdsKitAppIdentifier"] = value;
    const NPM::Effective pinned = NPM::merge(project, {plugin("Alpha", cases[1].a), plugin("Beta", cases[1].b)});
    EXPECT_TRUE(pinned.conflicts.empty());
    EXPECT_EQ(pinned.ios.plistEntries.at("AdsKitAppIdentifier").text, "mine");
    EXPECT_EQ(pinned.notes.size(), 2u);
}

TEST_F(NativePluginMerge, DuplicateConfigFileAndAndroidClassNameFailNamingBothFiles) {
    const fs::path native = root / "plugins" / "native";
    write(native / "android" / "google-services.json", "{}");
    write(native / "android" / "java" / "a" / "Ads.java", "package a;\npublic class Ads {}\n");
    write(native / "Firebase" / "plugin.yaml", "schemaVersion: 1\nname: Firebase\n");
    write(native / "Firebase" / "android" / "google-services.json", "{}");
    write(native / "TestAds" / "plugin.yaml", "schemaVersion: 1\nname: TestAds\n");
    write(native / "TestAds" / "android" / "Ads.kt", "package b\nobject Ads\n");
    const NPM::Effective e = NPM::compute(root, {});
    std::string config, classes;
    for (const NPM::Conflict& c : e.conflicts) {
        if (c.key == "android.config_files") config = c.message;
        if (c.key == "android.classes") classes = c.message;
    }
    EXPECT_TRUE(contains(config, "plugins/native/android/google-services.json") && contains(config, "plugins/native/Firebase/android/google-services.json"))
        << config;
    EXPECT_TRUE(contains(classes, "plugins/native/android/java/a/Ads.java") && contains(classes, "plugins/native/TestAds/android/Ads.kt")) << classes;
    EXPECT_EQ(e.androidModules(), (std::vector<std::string>{"TestAds"})) << "a folder with only a config file needs no Gradle module";
}

TEST_F(NativePluginMerge, MissingValueFailsOnlyItsPlatformsAndValuesAreSubstituted) {
    const std::string yaml =
        "schemaVersion: 1\nname: TestAds\nvalues:\n  - {name: TEST_APP_ID, required: true, platforms: [android]}\n"
        "android:\n  permissions: [com.google.android.gms.permission.AD_ID]\n"
        "  manifest_application_xml: '<meta-data android:name=\"app\" android:value=\"${TEST_APP_ID}\"/><x a=\"${applicationId}\"/>'\n";
    const NPM::Effective unset = NPM::merge({}, {plugin("TestAds", yaml)});
    ASSERT_EQ(unset.missing.size(), 1u);
    EXPECT_EQ(unset.errorFor("android"), "Plugin TestAds needs TEST_APP_ID: set it in Project Settings > Native Plugins > TestAds");
    EXPECT_EQ(unset.errorFor("web"), "") << "the value does not apply to the web";

    NPM::ProjectInput project;
    project.values["TestAds"]["TEST_APP_ID"] = "ca-app-pub-1~2";
    project.values["Gone"]["X"] = "kept";
    const NPM::Effective set = NPM::merge(project, {plugin("TestAds", yaml)});
    EXPECT_TRUE(set.missing.empty());
    EXPECT_TRUE(contains(set.android.manifestApplicationXml, "android:value=\"ca-app-pub-1~2\""));
    EXPECT_TRUE(contains(set.android.manifestApplicationXml, "${applicationId}")) << "an undeclared name is left for Gradle";
    EXPECT_EQ(set.android.extraPermissions, (std::vector<std::string>{"com.google.android.gms.permission.AD_ID"}));
    EXPECT_EQ(set.orphanValues.count("Gone"), 1u) << "a removed plugin's value stays, unused";
}

TEST_F(NativePluginMerge, ManifestSchemaNameAndUnknownKeys) {
    NPM::Manifest m;
    std::vector<std::string> warnings;
    std::string error;
    EXPECT_FALSE(NPM::parseManifest("schemaVersion: 2\nname: A\n", "plugins/native/A/plugin.yaml", "A", m, warnings, error));
    EXPECT_TRUE(contains(error, "is schema 2") && contains(error, "reads schema 1")) << error;
    EXPECT_FALSE(NPM::parseManifest("schemaVersion: 1\nname: B\n", "plugins/native/A/plugin.yaml", "A", m, warnings, error));
    EXPECT_TRUE(contains(error, "must equal the folder's name")) << error;
    EXPECT_TRUE(NPM::parseManifest("schemaVersion: 1\nname: a\nfuture: 1\nandroid:\n  later: []\n", "plugins/native/A/plugin.yaml", "A", m, warnings, error))
        << error;
    ASSERT_EQ(warnings.size(), 2u);
    EXPECT_EQ(warnings[0], "plugins/native/A/plugin.yaml:3: unknown key future is ignored (written for a newer editor?)");
    EXPECT_TRUE(contains(warnings[1], ":5: unknown key android.later")) << warnings[1];
    EXPECT_TRUE(NPM::isPluginName("Ad-Mob_2"));
    EXPECT_FALSE(NPM::isPluginName("Android"));
    EXPECT_FALSE(NPM::isPluginName("2x"));
    // the template New Plugin Folder writes reads back
    warnings.clear();
    EXPECT_TRUE(NPM::parseManifest(NPM::manifestTemplate("AdsKit"), "plugin.yaml", "AdsKit", m, warnings, error)) << error;
    EXPECT_TRUE(warnings.empty());
}

TEST_F(NativePluginMerge, FlatProjectIsUnchangedAndAFolderWithoutManifestIsIgnoredWithAWarning) {
    NPM::ProjectInput project;
    project.android.gradleDependencies = {"g:n:1", "g:n:2"};
    project.android.manifestXml = "<queries/>";
    project.ios.cocoapods = {{"Pod", "1.0", ""}};
    project.web.scriptUrls = {"https://x/sdk.js"};
    write(root / "plugins" / "native" / "android" / "A.java", "public class A {}\n");
    write(root / "plugins" / "native" / "Notes" / "readme.txt", "x");
    const NPM::Effective e = NPM::compute(root, project);
    EXPECT_TRUE(e.android == project.android) << "the effective settings of a flat project are its own";
    EXPECT_TRUE(e.ios.cocoapods == project.ios.cocoapods);
    EXPECT_EQ(e.web.scriptUrls, project.web.scriptUrls);
    EXPECT_FALSE(e.hasPluginFolders());
    ASSERT_EQ(e.warnings.size(), 1u);
    EXPECT_TRUE(contains(e.warnings[0], "plugins/native/Notes is ignored")) << e.warnings[0];
    EXPECT_EQ(e.errorFor("all"), "");
}

TEST_F(NativePluginMerge, FingerprintInputsListAndroidPluginsOnly) {
    const fs::path native = root / "plugins" / "native";
    write(native / "Ads" / "plugin.yaml", "schemaVersion: 1\nname: Ads\nvalues: [{name: ID, default: x, platforms: [android]}]\n"
                                          "android: {gradle_dependencies: ['g:n:1']}\n");
    write(native / "Ads" / "android" / "Ads.kt", "object Ads\n");
    write(native / "Store" / "plugin.yaml", "schemaVersion: 1\nname: Store\nios: {frameworks: [StoreKit]}\n");
    const NPM::Effective e = NPM::compute(root, {});
    const auto inputs = NPM::androidFingerprintInputs(e, root);
    std::vector<std::string> names;
    for (const auto& [name, value] : inputs) names.push_back(name);
    EXPECT_EQ(names, (std::vector<std::string>{"plugin/Ads/android/Ads.kt", "plugin/Ads/plugin.yaml", "plugin/Ads/value/ID",
                                               "settings/android.gradle_dependencies/0000"}));
    EXPECT_EQ(e.ios.frameworks, (std::vector<std::string>{"StoreKit"}));
}

}
