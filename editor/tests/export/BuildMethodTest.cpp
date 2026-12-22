// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Which method a build uses (docs/specs/S30-shipping.md R5, AC3): a prebuilt player unless the
// project needs native code, each reason named.

#include "support/ExporterTestAccess.h"
#include "support/TestTempDir.h"

#include "Exporter.h"
#include "Generator.h"
#include "Project.h"
#include "export/AndroidNativeBuild.h"
#include "export/EngineLibrary.h"
#include "platform/AndroidPackager.h"
#include "platform/IosProject.h"
#include "players/PlayerRuntimes.h"
#include "Scene.h"
#include "Stream.h"
#include "buildprofile/BuildProfile.h"
#include "component/MeshComponent.h"
#include "settings/SettingsRegistry.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <fstream>
#include <iterator>

namespace build_method_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;


    bool hasReason(const BuildMethodChoice& choice, const std::string& part) {
        return std::any_of(choice.reasons.begin(), choice.reasons.end(),
                           [&part](const std::string& reason) { return reason.find(part) != std::string::npos; });
    }

    SceneProject& addScene(Project& project, uint32_t id) {
        SceneProject scene;
        scene.id = id;
        scene.name = "Scene" + std::to_string(id);
        project.getScenes().push_back(scene);
        return project.getScenes().back();
    }

    ExportConfig linuxConfig() {
        ExportConfig config;
        config.mode = ExportMode::Player;
        config.platform = BuildPlatform::Linux;
        return config;
    }

    ExportConfig configFor(BuildPlatform platform) {
        ExportConfig config = linuxConfig();
        config.platform = platform;
        return config;
    }

    bool hasCarried(const BuildMethodChoice& choice, const std::string& part) {
        return std::any_of(choice.carried.begin(), choice.carried.end(),
                           [&part](const std::string& item) { return item.find(part) != std::string::npos; });
    }

    // a project on disk (plugins/native is read from its folder), one scene
    std::unique_ptr<Project> projectIn(const fs::path& root) {
        fs::create_directories(root / "assets");
        fs::create_directories(root / "lua");
        std::ofstream(root / "project.yaml") << "name: native\nassetsDir: assets\nluaDir: lua\n";
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        EXPECT_TRUE(project->loadProject(root, false));
        addScene(*project, 1);
        return project;
    }

}

namespace build_method_test {

using namespace build_method_test;

TEST(BuildMethod, APlainProjectUsesThePrebuiltPlayer) {
    Project project;
    addScene(project, 1);
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, linuxConfig(), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt);
    EXPECT_TRUE(choice.reasons.empty());
}

TEST(BuildMethod, CppScriptsCompile) {
    TestTempDir dir("build-method");
    TestTempDir::write(dir / "scripts/Player.cpp", "int x;\n");
    TestTempDir::write(dir / "scripts/Player.h", "#pragma once\n");
    Project project;
    addScene(project, 1);
    project.setScriptDirs({dir / "scripts"});
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, linuxConfig(), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "C++ scripts (")) << (choice.reasons.empty() ? "" : choice.reasons.front());
    EXPECT_TRUE(hasReason(choice, "Player.cpp"));
    EXPECT_FALSE(hasReason(choice, "Player.h")) << "a header alone compiles nothing";
}

TEST(BuildMethod, CppScriptsOfTheScenesCompile) {
    // a C++ script a scene uses, outside any script directory (tools/fixtures/prefab-runtime)
    TestTempDir dir("build-method");
    TestTempDir::write(dir / "cpp/Spawner.cpp", "int spawner;\n");
    Project project;
    SceneProject& scene = addScene(project, 1);
    SceneScriptSource script;
    script.path = dir / "cpp/Spawner.cpp";
    scene.cppScripts.push_back(script);
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, linuxConfig(), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "Spawner.cpp")) << (choice.reasons.empty() ? "" : choice.reasons.front());
}

TEST(BuildMethod, ContentSizeNeverForcesCompile) {
    // components hold what they are given (mesh-memory): no capacity of a player to pass
    Project project;
    SceneProject& scene = addScene(project, 1);
    scene.scene = new Scene();
    const Entity entity = scene.scene->createEntity();
    MeshComponent mesh;
    mesh.numSubmeshes = 24;
    mesh.submeshes[23].material.name = "last";
    mesh.bonesMatrix.resize(200);
    scene.scene->addComponent<MeshComponent>(entity, mesh);
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, linuxConfig(), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << (choice.reasons.empty() ? "" : choice.reasons.front());
    delete scene.scene;
    scene.scene = nullptr;
}

TEST(BuildMethod, PlayerWithCapacitiesIsRefused) {
    // a player packaged when components had fixed arrays would cut what the scenes hold
    Project project;
    addScene(project, 1);
    PlayerInfo old;
    old.id = "linux-x64-glcore-release";
    old.capacities["MAX_BONES"] = 128;
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, linuxConfig(), &old);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "fixed array capacities")) << (choice.reasons.empty() ? "" : choice.reasons.front());
}

TEST(BuildMethod, ForcedCompile) {
    Project project;
    addScene(project, 1);
    ExportConfig forced = linuxConfig();
    forced.method = BuildMethod::Compile;
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(&project, forced, nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "Compile chosen"));
}

// mobile-shipping: a prebuilt build never drops plugins/native silently; each input is carried
// or a reason to compile, named

TEST(BuildMethod, NativeCppPluginsCompile) {
    // red before mobile-shipping: plugins/native/cpp was outside the C++ scan, the build went prebuilt
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/cpp/SteamPlugin.cpp", "int steam;\n");
    auto project = projectIn(dir.path());
    for (BuildPlatform platform : {BuildPlatform::Linux, BuildPlatform::Windows, BuildPlatform::Web, BuildPlatform::Android, BuildPlatform::IOS}) {
        const BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(platform), nullptr);
        EXPECT_EQ(choice.method, BuildMethod::Compile) << buildPlatformName(platform);
        EXPECT_TRUE(hasReason(choice, "C++ native plugins (plugins/native/cpp/SteamPlugin.cpp)")) << buildPlatformName(platform);
    }
}

TEST(BuildMethod, AndroidCodePluginsCompile) {
    // red before mobile-shipping: the prebuilt APK left the Java plugin and the Gradle dependency out
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/android/java/com/me/Ads.java", "package com.me; public class Ads {}\n");
    auto project = projectIn(dir.path());
    BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "Java/Kotlin plugins (plugins/native/android/java/com/me/Ads.java)"));
    // the other platforms have nothing of it to build
    EXPECT_EQ(Exporter::chooseBuildMethod(project.get(), linuxConfig(), nullptr).method, BuildMethod::Prebuilt);

    fs::remove_all(dir / "plugins");
    project->getAndroidProjectSettings().gradleDependencies = {"com.example:sdk:1.0"};
    choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "Gradle dependencies (android.gradle_dependencies) (com.example:sdk:1.0)"));
}

// red before the review fix: any file of plugins/native/android forced a compile
TEST(BuildMethod, AndroidNotesCompileNothing) {
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/android/README.md", "How the ads plugin is set up.\n");
    TestTempDir::write(dir / "plugins/native/android/notes/setup.txt", "keys\n");
    auto project = projectIn(dir.path());
    BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << (choice.reasons.empty() ? "" : choice.reasons.front());
    // what the export's Gradle module reads does
    for (const char* file : {"res/values/strings.xml", "AndroidManifest.xml", "proguard-rules.pro"}) {
        TestTempDir::write(dir / "plugins/native/android" / file, "<x/>\n");
        choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
        EXPECT_EQ(choice.method, BuildMethod::Compile) << file;
        EXPECT_TRUE(hasReason(choice, std::string("plugins/native/android/") + file)) << file;
        fs::remove(dir / "plugins/native/android" / file);
    }
}

TEST(BuildMethod, AndroidManifestSettingsAreCarried) {
    TestTempDir dir("build-method-native");
    auto project = projectIn(dir.path());
    AndroidProjectSettings& android = project->getAndroidProjectSettings();
    android.extraPermissions = {"com.google.android.gms.permission.AD_ID"};
    android.manifestApplicationXml = "<meta-data android:name=\"k\" android:value=\"v\"/>";
    BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << (choice.reasons.empty() ? "" : choice.reasons.front());
    EXPECT_TRUE(hasCarried(choice, "com.google.android.gms.permission.AD_ID"));
    EXPECT_TRUE(hasCarried(choice, "android.manifest_application_xml"));
    // merge rules need Gradle's manifest merger
    android.manifestXml = "<uses-permission android:name=\"android.permission.CAMERA\" tools:node=\"remove\"/>";
    choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Android), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "android.manifest_xml uses tools: merge rules"));
}

TEST(BuildMethod, MacObjectiveCPluginsCompile) {
    // red before mobile-shipping: the prebuilt macOS bundle left the plugin out
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/macos/Store.m", "@implementation Store\n@end\n");
    auto project = projectIn(dir.path());
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::MacOS), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "Objective-C/Swift plugins for macOS (plugins/native/macos/Store.m)"));
    EXPECT_EQ(Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), nullptr).method, BuildMethod::Prebuilt)
        << "a macOS plugin is not iOS's";
}

TEST(BuildMethod, IosPluginsAreCarried) {
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/ios/Device.m", "@implementation Device\n@end\n");
    auto project = projectIn(dir.path());
    project->getIOSProjectSettings().swiftPackages.push_back({"https://github.com/example/sdk", "1.0.0", {"Sdk"}});
    BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << (choice.reasons.empty() ? "" : choice.reasons.front());
    EXPECT_TRUE(hasCarried(choice, "iOS plugins (plugins/native/ios/Device.m)"));
    EXPECT_TRUE(hasCarried(choice, "Swift packages"));

    // a runtime from before native plugins (no include/JasperNative.h in its template)
    PlayerInfo old;
    old.id = "ios-arm64-metal-release";
    choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), &old);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "ios-arm64-metal-release player runtime cannot take native plugins"));
    old.features.push_back("nativeplugins");
    EXPECT_EQ(Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), &old).method, BuildMethod::Prebuilt);

    // CocoaPods need pod install and the workspace of the source export
    project->getIOSProjectSettings().cocoapods.push_back({"Google-Mobile-Ads-SDK", "", ""});
    choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_TRUE(hasReason(choice, "CocoaPods (ios.cocoapods)"));
}

// red before platform-build: the editor's .meta of a plugin file was listed as carried, and a
// .meta left in a plugin folder made a build compile
TEST(BuildMethod, EditorSidecarsAreNeitherCarriedNorAReason) {
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/ios/Device.h", "@interface Device\n@end\n");
    TestTempDir::write(dir / "plugins/native/ios/Device.h.meta", "guid: 1\n");
    TestTempDir::write(dir / "plugins/native/ios/Device.m", "@implementation Device\n@end\n");
    TestTempDir::write(dir / "plugins/native/macos/Removed.h.meta", "guid: 2\n");
    TestTempDir::write(dir / "plugins/native/android/res/drawable/icon.png.meta", "guid: 3\n");
    auto project = projectIn(dir.path());
    BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::IOS), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << (choice.reasons.empty() ? "" : choice.reasons.front());
    EXPECT_TRUE(hasCarried(choice, "iOS plugins (plugins/native/ios/Device.h, plugins/native/ios/Device.m)"))
        << (choice.carried.empty() ? "" : choice.carried.front());
    for (BuildPlatform platform : {BuildPlatform::MacOS, BuildPlatform::Android}) {
        choice = Exporter::chooseBuildMethod(project.get(), configFor(platform), nullptr);
        EXPECT_EQ(choice.method, BuildMethod::Prebuilt) << buildPlatformName(platform) << ": " << (choice.reasons.empty() ? "" : choice.reasons.front());
    }
}

TEST(BuildMethod, WebPluginsAreCarried) {
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/web/poki.js", "JasperNative.register('Poki', {});\n");
    auto project = projectIn(dir.path());
    project->getWebProjectSettings().scriptUrls = {"https://game-cdn.poki.com/scripts/v2/poki-sdk.js"};
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), configFor(BuildPlatform::Web), nullptr);
    EXPECT_EQ(choice.method, BuildMethod::Prebuilt);
    EXPECT_TRUE(hasCarried(choice, "Web plugins (plugins/native/web/poki.js)"));
    EXPECT_TRUE(hasCarried(choice, "web.script_urls"));
}

TEST(BuildMethod, MockOnlyPluginsWarn) {
    TestTempDir dir("build-method-native");
    TestTempDir::write(dir / "plugins/native/android/java/com/me/Ads.java", "package com.me; public class Ads {}\n");
    auto project = projectIn(dir.path());
    EXPECT_TRUE(Exporter::chooseBuildMethod(project.get(), linuxConfig(), nullptr).nativeWarnings.empty()) << "no mock: no warning";
    TestTempDir::write(dir / "lua/native_mocks/Ads.lua", "return {}\n");
    const BuildMethodChoice choice = Exporter::chooseBuildMethod(project.get(), linuxConfig(), nullptr);
    ASSERT_EQ(choice.nativeWarnings.size(), 1u);
    EXPECT_NE(choice.nativeWarnings[0].find("\"Ads\" has no code for linux"), std::string::npos) << choice.nativeWarnings[0];
    EXPECT_NE(choice.nativeWarnings[0].find("native_mocks/Ads.lua"), std::string::npos);
}

TEST(BuildMethod, PlayerIds) {
    ExportConfig config = linuxConfig();
    EXPECT_EQ(Exporter::playerIdFor(config, false), "linux-x64-glcore-release");
    config.graphicBackend = "vulkan";
    EXPECT_EQ(Exporter::playerIdFor(config, true), "linux-x64-vulkan-development");
    config.platform = BuildPlatform::Web;
    config.graphicBackend = "";
    EXPECT_EQ(Exporter::playerIdFor(config, false), "web-wasm32-gles3-release");
    config.platform = BuildPlatform::MacOS;
    EXPECT_EQ(Exporter::playerIdFor(config, false), "macos-universal-metal-release");
    config.platform = BuildPlatform::Android;
    EXPECT_EQ(Exporter::playerIdFor(config, false), "android-universal-gles3-release");
}

// Android packages (docs/specs/S30-shipping.md R13): an App Bundle by default, so Google Play
// serves each device one ABI; per-ABI APKs and the universal APK are explicit choices
TEST(AndroidPackage, AppBundleByDefaultAndTheFormatNames) {
    Project project;
    EXPECT_EQ(project.getAndroidProjectSettings().packageFormat, "aab");
    EXPECT_EQ(ExportConfig().androidFormat, AndroidFormat::Aab);
    for (AndroidFormat format : {AndroidFormat::Aab, AndroidFormat::ApkPerAbi, AndroidFormat::Apk}) {
        AndroidFormat parsed = AndroidFormat::Aab;
        EXPECT_TRUE(parseAndroidFormat(androidFormatName(format), parsed)) << androidFormatName(format);
        EXPECT_EQ(parsed, format);
    }
    EXPECT_STREQ(androidFormatName(AndroidFormat::Apk), "apk");
    AndroidFormat parsed = AndroidFormat::ApkPerAbi;
    EXPECT_FALSE(parseAndroidFormat("universal", parsed));
    EXPECT_EQ(parsed, AndroidFormat::ApkPerAbi) << "an unknown word leaves the format as it was";
}

TEST(AndroidPackage, SelectedAbisAndTheirLibrarySizes) {
    AndroidProjectSettings settings;
    settings.abiArm64V8a = true;
    settings.abiArmeabiV7a = true;
    settings.abiX86_64 = true;
    EXPECT_EQ(platform::selectedAndroidAbis(settings), (std::vector<std::string>{"arm64-v8a", "armeabi-v7a", "x86_64"}));

    TestTempDir dir("android-sizes");
    TestTempDir::write(dir / "lib/arm64-v8a/libjasperengine-android.so", std::string(100, 'a'));
    TestTempDir::write(dir / "lib/arm64-v8a/libc++_shared.so", std::string(20, 'c'));
    TestTempDir::write(dir / "lib/arm64-v8a/README.txt", "not a library");
    TestTempDir::write(dir / "lib/armeabi-v7a/libjasperengine-android.so", std::string(70, 'a'));
    const auto sizes = platform::androidLibrarySizes(dir.path(), {"arm64-v8a", "armeabi-v7a", "x86_64"});
    ASSERT_EQ(sizes.size(), 3u);
    EXPECT_EQ(sizes[0], (std::pair<std::string, uint64_t>{"arm64-v8a", 120}));
    EXPECT_EQ(sizes[1], (std::pair<std::string, uint64_t>{"armeabi-v7a", 70}));
    EXPECT_EQ(sizes[2], (std::pair<std::string, uint64_t>{"x86_64", 0})) << "an ABI the runtime lacks weighs nothing";
}

// mobile-shipping: the code-free native settings reach a prebuilt package's manifest (red before:
// the prebuilt package read only the Player permissions)
TEST(AndroidPackage, CarriesNativeManifestSettings) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    package.settings.extraPermissions = {"com.google.android.gms.permission.AD_ID"};
    package.settings.manifestXml = "<queries>\n    <package android:name=\"com.example.other\"/>\n</queries>";
    package.settings.manifestApplicationXml = "<meta-data android:name=\"com.example.APP_ID\" android:value=\"42\"/>";
    std::string manifest, error;
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    const size_t permission = manifest.find("<uses-permission android:name=\"com.google.android.gms.permission.AD_ID\" />");
    const size_t queries = manifest.find("    <queries>\n        <package android:name=\"com.example.other\"/>\n    </queries>");
    const size_t application = manifest.find("<application");
    const size_t metaData = manifest.find("        <meta-data android:name=\"com.example.APP_ID\" android:value=\"42\"/>");
    const size_t applicationEnd = manifest.find("</application>");
    ASSERT_NE(permission, std::string::npos) << manifest;
    ASSERT_NE(queries, std::string::npos) << manifest;
    ASSERT_NE(metaData, std::string::npos) << manifest;
    EXPECT_LT(permission, application);
    EXPECT_LT(queries, application);
    EXPECT_GT(metaData, application);
    EXPECT_LT(metaData, applicationEnd);
    EXPECT_EQ(manifest.find("{{NATIVE_"), std::string::npos) << "both native markers filled";

    package.settings.manifestXml = "<queries>";
    EXPECT_FALSE(platform::writeAndroidManifest(package, templateText, manifest, error));
    EXPECT_NE(error.find("android.manifest_xml"), std::string::npos) << error;
}

// Patch And Run reaches a Development Build's files through run-as, which needs android:debuggable;
// a release package never says it, and a runtime whose template predates the marker builds as before
// (docs/specs/build-and-run-on-device.md R9, AC7)
TEST(AndroidPackage, DebuggableOnlyInDevelopmentBuilds) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    std::string manifest, error;
    package.debug = true;
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    const size_t application = manifest.find("<application");
    const size_t debuggable = manifest.find("android:debuggable=\"true\"");
    ASSERT_NE(debuggable, std::string::npos) << manifest;
    EXPECT_GT(debuggable, application);
    EXPECT_LT(debuggable, manifest.find('>', application)) << "an attribute of <application>: " << manifest;
    EXPECT_EQ(manifest.find("{{DEBUGGABLE}}"), std::string::npos);

    package.debug = false;
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    EXPECT_EQ(manifest.find("debuggable"), std::string::npos) << manifest;
    EXPECT_EQ(manifest.find("{{DEBUGGABLE}}"), std::string::npos);

    // a runtime of an older editor: no marker, the package as before
    std::string older = templateText;
    older.erase(older.find("{{DEBUGGABLE}}"), std::string("{{DEBUGGABLE}}").size());
    package.debug = true;
    ASSERT_TRUE(platform::writeAndroidManifest(package, older, manifest, error)) << error;
    EXPECT_EQ(manifest.find("debuggable"), std::string::npos) << manifest;

    TestTempDir dir("android-debuggable-marker");
    TestTempDir::write(dir / "AndroidManifest.template.xml", templateText);
    EXPECT_TRUE(platform::androidRuntimeHasDebuggableMarker(dir.path()));
    TestTempDir::write(dir / "AndroidManifest.template.xml", older);
    EXPECT_FALSE(platform::androidRuntimeHasDebuggableMarker(dir.path()));
}

// A package declares the permissions it is given (Exporter::androidManifestPermissions: the ticked ones and what
// the code, the settings and a Development Build need, as a Gradle project of the game does: #1133), then the
// native plugins' extra ones, each once. A Development Build's INTERNET (the remote console's listener,
// docs/specs/console-variables-and-remote-console.md R22) is decided there now, for every route
// (AndroidProject.DevelopmentManifestDeclaresInternet), not here
TEST(AndroidPackage, DeclaresItsPermissionsOnce) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    package.debug = true;
    std::string manifest, error;
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    EXPECT_EQ(manifest.find("<uses-permission"), std::string::npos) << "only what it is given: " << manifest;

    const std::string internet = "<uses-permission android:name=\"android.permission.INTERNET\" />";
    const std::string networkState = "<uses-permission android:name=\"android.permission.ACCESS_NETWORK_STATE\" />";
    const std::string adId = "<uses-permission android:name=\"com.google.android.gms.permission.AD_ID\" />";
    package.permissions = {"android.permission.INTERNET", "android.permission.ACCESS_NETWORK_STATE"};
    package.settings.extraPermissions = {"android.permission.INTERNET", "com.google.android.gms.permission.AD_ID"};
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    const size_t at = manifest.find(internet);
    ASSERT_NE(at, std::string::npos) << manifest;
    EXPECT_EQ(manifest.find(internet, at + 1), std::string::npos) << "once: " << manifest;
    EXPECT_LT(at, manifest.find(networkState));
    EXPECT_LT(manifest.find(networkState), manifest.find(adId));
    EXPECT_LT(manifest.find(adId), manifest.find("<application"));
}

// Android 16 (target API 36) ignores the orientation lock of apps on large screens unless they
// declare a game (red before: no appCategory, so a portrait game rotated on tablets and foldables).
// The editor adds it, not the runtime's template, so older runtimes get it; a template that already
// says it keeps one
TEST(AndroidPackage, DeclaresAGame) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    std::string manifest, error;
    ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
    const size_t application = manifest.find("<application");
    const size_t category = manifest.find("android:appCategory=\"game\"");
    ASSERT_NE(category, std::string::npos) << manifest;
    EXPECT_GT(category, application);
    EXPECT_LT(category, manifest.find('>', application)) << "an attribute of <application>: " << manifest;

    std::string declared = templateText;
    declared.insert(declared.find("<application") + std::string("<application").size(), " android:appCategory=\"game\"");
    ASSERT_TRUE(platform::writeAndroidManifest(package, declared, manifest, error)) << error;
    EXPECT_EQ(manifest.find("appCategory"), manifest.rfind("appCategory")) << manifest;
}

// content-bundles R32: a game's downloaded bundles (files/bundles) stay out of Android's Auto Backup,
// whose 25 MB they would exceed (the whole backup is then skipped): the rules of API 23-30 and 31+,
// each only when the SDK the manifest links against (the target) has its attribute, none when the
// app is not backed up, and none from a runtime whose template has no marker (it has no rule files)
TEST(AndroidPackage, KeepsDownloadedBundlesOutOfAutoBackup) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    auto manifestOf = [&](bool allowBackup, unsigned int targetSdk, const std::string& text) {
        package.settings.allowBackup = allowBackup;
        package.settings.targetSdk = targetSdk;
        std::string manifest, error;
        EXPECT_TRUE(platform::writeAndroidManifest(package, text, manifest, error)) << error;
        EXPECT_EQ(manifest.find("{{BACKUP_RULES}}"), std::string::npos) << manifest;
        return manifest;
    };
    const char* const older = "android:fullBackupContent=\"@xml/jasperengine_backup_rules\"";
    const char* const newer = "android:dataExtractionRules=\"@xml/jasperengine_data_extraction_rules\"";
    const std::string manifest = manifestOf(true, 36, templateText);
    const size_t application = manifest.find("<application");
    for (const char* attribute : {older, newer}) {
        const size_t at = manifest.find(attribute);
        ASSERT_NE(at, std::string::npos) << manifest;
        EXPECT_GT(at, application);
        EXPECT_LT(at, manifest.find('>', application)) << "an attribute of <application>: " << manifest;
    }
    const std::string api30 = manifestOf(true, 30, templateText);
    EXPECT_NE(api30.find(older), std::string::npos) << api30;
    EXPECT_EQ(api30.find("dataExtractionRules"), std::string::npos) << "android-30's android.jar has no such attribute: " << api30;
    EXPECT_EQ(manifestOf(true, 22, templateText).find("BackupContent"), std::string::npos);
    EXPECT_EQ(manifestOf(false, 36, templateText).find("jasperengine_"), std::string::npos) << "no backup, no rules";
    std::string noMarker = templateText;
    noMarker.erase(noMarker.find("{{BACKUP_RULES}}"), std::string("{{BACKUP_RULES}}").size());
    EXPECT_EQ(manifestOf(true, 36, noMarker).find("jasperengine_"), std::string::npos) << "a runtime of an older editor";

    // the rule files the attributes name, among the player's resources, leave out data://bundles/
    const fs::path xml = fs::path(JASPER_TEST_REPO_DIR) / "engine/workspaces/androidstudio/app/src/main/res/xml";
    for (const char* name : {"jasperengine_backup_rules.xml", "jasperengine_data_extraction_rules.xml"}) {
        const std::string rules = TestTempDir::read(xml / name);
        EXPECT_NE(rules.find("<exclude domain=\"file\" path=\"bundles/\" />"), std::string::npos) << name << ": " << rules;
    }
    // the compile route's app manifest names the same files
    const std::string workspace = TestTempDir::read(fs::path(JASPER_TEST_REPO_DIR) / "engine/workspaces/androidstudio/app/src/main/AndroidManifest.xml");
    EXPECT_NE(workspace.find(older), std::string::npos);
    EXPECT_NE(workspace.find(newer), std::string::npos);
}

// native libraries as the Android Gradle plugin packages them: compressed in an APK for devices
// before Android 6 (extracted at install), stored from minSdk 23 and in a bundle
TEST(AndroidPackage, NativeLibrariesCompressedBelowApi23) {
    std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
    ASSERT_TRUE(in);
    const std::string templateText((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    auto manifestOf = [&](AndroidFormat format, unsigned int minSdk) {
        package.format = format;
        package.settings.minSdk = minSdk;
        std::string manifest, error;
        EXPECT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
        return manifest;
    };
    EXPECT_NE(manifestOf(AndroidFormat::Apk, 21).find("android:extractNativeLibs=\"true\""), std::string::npos);
    EXPECT_NE(manifestOf(AndroidFormat::ApkPerAbi, 22).find("android:extractNativeLibs=\"true\""), std::string::npos);
    EXPECT_NE(manifestOf(AndroidFormat::Apk, 23).find("android:extractNativeLibs=\"false\""), std::string::npos);
    EXPECT_NE(manifestOf(AndroidFormat::Aab, 21).find("android:extractNativeLibs=\"false\""), std::string::npos)
        << "a bundle keeps them stored: bundletool makes each device's APK";
    package.format = AndroidFormat::Apk;
    package.settings.minSdk = 21;
    EXPECT_TRUE(platform::compressesNativeLibraries(package));
    package.settings.minSdk = 26;
    EXPECT_FALSE(platform::compressesNativeLibraries(package));
}

// ---------------------------------------------------------------- Android signing (S47 R3)

TEST(AndroidSigning, KeytoolsAnswersInWordsAUserCanActOn) {
    const fs::path keystore = "release.keystore";
    const auto describe = [&keystore](const std::string& output) { return platform::describeKeystoreFailure(output, keystore, "game"); };
    for (const char* wrongStore : {"keytool error: java.io.IOException: keystore password was incorrect",
                                   "keytool error: java.io.IOException: Keystore was tampered with, or password was incorrect"}) {
        EXPECT_NE(describe(wrongStore).find("password of the keystore release.keystore is wrong"), std::string::npos) << wrongStore;
        EXPECT_NE(describe(wrongStore).find("JASPER_ANDROID_KS_PASS"), std::string::npos) << wrongStore;
    }
    EXPECT_NE(describe("keytool error: java.security.UnrecoverableKeyException: Cannot recover key").find("password of the key game"), std::string::npos);
    EXPECT_NE(describe("keytool error: java.lang.Exception: Alias <gmae> does not exist").find("has no key named game"), std::string::npos);
    EXPECT_NE(describe("keytool error: java.io.IOException: Invalid keystore format").find("is not a keystore"), std::string::npos);
    EXPECT_EQ(describe("keytool error: java.lang.OutOfMemoryError"), "");
}

}  // namespace build_method_test

// A prebuilt package with stand-ins for the SDK's and the JDK's tools: what each is given, in a log
// (the real tools: tools/ci/android_packaging.sh)
#ifndef _WIN32
namespace build_method_test {

    class ScopedVariable {
    public:
        ScopedVariable(const char* name, const std::string& value): name(name) {
            const char* old = std::getenv(name);
            had = old != nullptr;
            if (old) previous = old;
            setenv(name, value.c_str(), 1);
        }
        ~ScopedVariable() {
            if (had) setenv(name, previous.c_str(), 1);
            else unsetenv(name);
        }
    private:
        const char* name;
        bool had = false;
        std::string previous;
    };

    void writeTool(const fs::path& path, const std::string& body) {
        TestTempDir::write(path, "#!/bin/sh\necho \"$(basename \"$0\") $*\" >> \"$FAKE_TOOLS_LOG\"\n" + body);
        fs::permissions(path, fs::perms::owner_all);
    }

    // copies the package every tool "makes" to the path given after `flag`
    std::string makesAfter(const std::string& flag) {
        return "while [ $# -gt 1 ]; do [ \"$1\" = \"" + flag + "\" ] && cp \"$FAKE_TOOLS_ZIP\" \"$2\"; shift; done\n";
    }

    struct FakeAndroid {
        TestTempDir dir{"android-tools"};
        fs::path log = dir / "tools.log";
        ScopedVariable sdk{"ANDROID_HOME", (dir / "sdk").string()};
        ScopedVariable jdk{"JAVA_HOME", (dir / "jdk").string()};
        ScopedVariable home{"HOME", (dir / "home").string()};
        ScopedVariable logVariable{"FAKE_TOOLS_LOG", log.string()};
        ScopedVariable zipVariable{"FAKE_TOOLS_ZIP", (dir / "package.zip").string()};
        platform::AndroidPackage package;
        CommandRunner runner;
        std::vector<BuildWarning> warnings;
        std::string error;

        FakeAndroid() {
            package.settings.abiArm64V8a = false;
            package.settings.abiArmeabiV7a = false;
            package.settings.abiX86_64 = true;
            const fs::path buildTools = dir / "sdk" / "build-tools" / "36.0.0";
            writeTool(buildTools / "aapt2", makesAfter("-o"));
            writeTool(buildTools / "zipalign", "for last; do :; done\ncp \"$FAKE_TOOLS_ZIP\" \"$last\"\n");
            writeTool(buildTools / "apksigner", makesAfter("--out"));
            TestTempDir::write(dir / "sdk" / "platforms" / ("android-" + std::to_string(package.settings.targetSdk)) / "android.jar", "jar");
            writeTool(dir / "jdk" / "bin" / "java", "for arg; do case \"$arg\" in --output=*) cp \"$FAKE_TOOLS_ZIP\" \"${arg#--output=}\";; esac; done\n");
            writeTool(dir / "jdk" / "bin" / "jarsigner", makesAfter("-signedjar"));
            // the keystore holds the alias FAKE_ALIAS, with the passwords FAKE_STORE and FAKE_KEY
            writeTool(dir / "jdk" / "bin" / "keytool", R"SH(store=; key=; alias=; made=; made_at=
while [ $# -gt 0 ]; do
    case "$1" in
        -genkeypair) made=1 ;;
        -keystore) made_at="$2"; shift ;;
        -alias) alias="$2"; shift ;;
        -storepass:file) store="$(cat "$2")"; shift ;;
        -keypass:file) key="$(cat "$2")"; shift ;;
    esac
    shift
done
if [ -n "$made" ]; then echo made > "$made_at"; exit 0; fi
if [ "$store" != "$FAKE_STORE" ]; then echo "keytool error: java.io.IOException: keystore password was incorrect"; exit 1; fi
if [ "$alias" != "$FAKE_ALIAS" ]; then echo "keytool error: java.lang.Exception: Alias <$alias> does not exist"; exit 1; fi
if [ "$key" != "$FAKE_KEY" ]; then echo "keytool error: java.security.UnrecoverableKeyException: Cannot recover key"; exit 1; fi
)SH");
            std::string zipError;
            ZipWriter zip;
            EXPECT_TRUE(zip.open(dir / "package.zip", zipError)) << zipError;
            EXPECT_TRUE(zip.add("AndroidManifest.xml", "x", 1, true, zipError)) << zipError;
            // the content where an APK and a bundle's asset pack hold it: the package's content
            // check (S98 REQ-13) finds every file it was given
            for (const char* entry : {"assets/game/project.bin", "game_content/assets/game/project.bin"})
                EXPECT_TRUE(zip.add(entry, "content", 7, false, zipError)) << zipError;
            EXPECT_TRUE(zip.finish(zipError)) << zipError;

            const fs::path runtime = dir / "runtime" / "android";
            std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / "engine/platform/android/player/AndroidManifest.template.xml");
            TestTempDir::write(runtime / "AndroidManifest.template.xml", std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
            TestTempDir::write(runtime / "res-flat.zip", "zip");
            TestTempDir::write(runtime / "stable-ids.txt", "");
            TestTempDir::write(runtime / "classes.dex", "dex");
            TestTempDir::write(runtime / "lib" / "x86_64" / "libjasperengine-android.so", "so");
            TestTempDir::write(dir / "content" / "project.bin", "content");
            package.label = "Game";
            package.applicationId = "com.example.game";
            package.runtimeDir = runtime;
            package.contentDir = dir / "content";
            package.projectPath = dir.path();
            package.workDir = dir / "work";
            package.output = dir / "out" / "Game.apk";
            package.format = AndroidFormat::Apk;
            package.bundletool = dir / "bundletool.jar";
            fs::create_directories(dir / "out");
            fs::create_directories(dir / "home");
        }

        bool build() {
            warnings.clear();
            error.clear();
            return platform::buildAndroidPackage(package, runner, []() { return false; }, warnings, error);
        }

        std::string tools() const {
            std::ifstream in(log);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        }

        void useKeystore(const std::string& alias, const std::string& storePassword, const std::string& keyPassword) {
            TestTempDir::write(dir / "release.keystore", "keystore");
            package.keystore = dir / "release.keystore";
            package.keystoreAlias = alias;
            package.keystorePassword = storePassword;
            package.keyPassword = keyPassword;
        }
    };

}

namespace build_method_test {

// S98 REQ-13, REQ-14, REQ-16: a content file the package lost fails the build naming it (red before:
// the build succeeded); hidden and VCS files are left out of the staging and said; a bundle's
// content is in its install-time asset pack; the debug key's package takes the Debug Package Suffix
TEST(AndroidPackage, EveryContentFileIsInThePackage) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "android"), key("FAKE_KEY", "android"), alias("FAKE_ALIAS", "androiddebugkey");
    android.package.debug = true;
    android.package.settings.debugPackageSuffix = ".dbg";
    TestTempDir::write(android.dir / "content" / "_Onboarding" / ".gitkeep", "");
    ASSERT_TRUE(android.build()) << android.error;
    ASSERT_EQ(android.warnings.size(), 1u);
    EXPECT_EQ(android.warnings.front().code, "W-ANDROID-ASSET-IGNORED");
    EXPECT_NE(android.warnings.front().message.find("_Onboarding/.gitkeep"), std::string::npos) << android.warnings.front().message;
    EXPECT_FALSE(fs::exists(android.package.workDir / "assets" / "game" / "_Onboarding" / ".gitkeep"));
    EXPECT_NE(android.tools().find("--rename-manifest-package com.example.game.dbg"), std::string::npos) << android.tools();

    TestTempDir::write(android.dir / "content" / "_Onboarding" / "a.png", "png");
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("lacks 1 file(s) of the game's content"), std::string::npos) << android.error;
    EXPECT_NE(android.error.find("assets/game/_Onboarding/a.png"), std::string::npos) << android.error;

    // a bundle: the pack's manifest is linked, the content looked up in game_content/
    android.package.format = AndroidFormat::Aab;
    android.package.output = android.dir / "out" / "Game.aab";
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("game_content/assets/game/_Onboarding/a.png"), std::string::npos) << android.error;
    const std::string packManifest = TestTempDir::read(android.package.workDir / "game_content-manifest.xml");
    EXPECT_NE(packManifest.find("<dist:install-time />"), std::string::npos) << packManifest;
    EXPECT_NE(packManifest.find("split=\"game_content\""), std::string::npos) << packManifest;
    fs::remove(android.dir / "content" / "_Onboarding" / "a.png");
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_NE(android.tools().find("--modules=" + (android.package.workDir / "base.zip").string() + "," +
                                   (android.package.workDir / "game_content.zip").string()), std::string::npos) << android.tools();
}

TEST(AndroidSigning, TheDebugKeyByDefaultMadeWhenMissing) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "android"), key("FAKE_KEY", "android"), alias("FAKE_ALIAS", "androiddebugkey");
    ASSERT_TRUE(android.build()) << android.error;
    const std::string tools = android.tools();
    EXPECT_NE(tools.find("-genkeypair"), std::string::npos) << tools;
    EXPECT_NE(tools.find("--ks " + (android.dir / "home/.android/debug.keystore").string() + " --ks-key-alias androiddebugkey"), std::string::npos) << tools;
    ASSERT_EQ(android.warnings.size(), 1u);
    EXPECT_EQ(android.warnings.front().code, "W-ANDROID-DEBUG-KEY") << "a release build signed for testing says so";

    android.package.debug = true;
    fs::remove(android.log);
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_EQ(android.tools().find("-genkeypair"), std::string::npos) << "the key is kept";
    EXPECT_TRUE(android.warnings.empty());
}

// plain http:// as the source export's Gradle project declares it (Exporter::androidNetworkSecurityConfig): the package
// compiles a network security config of its own (localhost always; other hosts per Player > Allow Insecure HTTP, which
// test_device_run.py's prebuilt test turns on) and its manifest names it, also from an older runtime's template (red
// before: neither, so a target API 28+ game could send no plain http://, localhost included)
TEST(AndroidPackage, DeclaresTheExportsCleartextPolicy) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "android"), key("FAKE_KEY", "android"), alias("FAKE_ALIAS", "androiddebugkey");
    ASSERT_TRUE(android.build()) << android.error;
    const std::string manifest = TestTempDir::read(android.package.workDir / "AndroidManifest.xml");
    const std::string attribute = "android:networkSecurityConfig=\"@xml/game_network_security_config\"";
    const size_t application = manifest.find("<application");
    const size_t at = manifest.find(attribute);
    ASSERT_NE(at, std::string::npos) << manifest;
    EXPECT_GT(at, application);
    EXPECT_LT(at, manifest.find('>', application)) << "an attribute of <application>: " << manifest;
    EXPECT_EQ(manifest.find("networkSecurityConfig", at + attribute.size()), std::string::npos) << "once: " << manifest;
    const fs::path config = android.package.workDir / "res" / "xml" / "game_network_security_config.xml";
    ASSERT_TRUE(fs::is_regular_file(config));
    const std::string xml = TestTempDir::read(config);
    EXPECT_NE(xml.find("<base-config cleartextTrafficPermitted=\"false\"/>"), std::string::npos) << xml;
    for (const char* host : {"localhost", "127.0.0.1", "::1"}) {
        EXPECT_NE(xml.find(std::string("<domain includeSubdomains=\"false\">") + host + "</domain>"), std::string::npos) << xml;
    }
    // compiled with the package's other resources, though the project has no icon of its own
    EXPECT_NE(android.tools().find("compile --dir " + (android.package.workDir / "res").string()), std::string::npos) << android.tools();
}

// Android builds declare API level 24 or higher (AndroidProjectSettings::MIN_SDK_FLOOR: the prebuilt engine libraries are
// built for it). A project of an older editor that stores a lower Min SDK loads and saves it unchanged, and an Android
// build (and a source export, which writes the Android Studio project) declares 24 with W-ANDROID-MIN-SDK; a desktop
// build says nothing; Min SDK refuses a lower value, but an older Build Profile's override still builds (red before: 21
// was the default, stored 21 built at 21 with no warning, and the row took 1)
TEST(AndroidMinSdk, AStoredLevelBelowTheFloorLoadsUnchangedAndBuildsAtTheFloor) {
    EXPECT_EQ(AndroidProjectSettings().minSdk, 24u);
    EXPECT_EQ(androidnative::Configure().minSdk, 24u);
    TestTempDir dir("android-min-sdk");
    fs::create_directories(dir / "old" / "assets");
    std::ofstream(dir / "old" / "project.yaml") << "name: Old\nassetsDir: assets\nandroid:\n  minSdk: 21\n  targetSdk: 30\n";
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "old", false));
    EXPECT_EQ(project.getAndroidProjectSettings().minSdk, 21u) << "loaded as stored";
    const YAML::Node saved = Stream::encodeProject(&project);
    const YAML::Node savedAndroid = saved["android"];
    EXPECT_EQ(savedAndroid && savedAndroid["minSdk"] ? savedAndroid["minSdk"].as<unsigned int>() : 0u, 21u) << "saved as stored";

    auto prepared = [&](ExportMode mode, BuildPlatform platform, std::vector<BuildWarning>& warnings) {
        Exporter exporter;
        return ExporterTestAccess::preparedAndroidMinSdk(exporter, &project, mode, platform, warnings);
    };
    auto onlyMinSdkWarning = [](const std::vector<BuildWarning>& warnings) {
        ASSERT_EQ(warnings.size(), 1u);
        EXPECT_EQ(warnings[0].code, "W-ANDROID-MIN-SDK");
        EXPECT_NE(warnings[0].message.find("Min SDK is 21"), std::string::npos) << warnings[0].message;
        EXPECT_NE(warnings[0].message.find("set Min SDK to 24 or higher"), std::string::npos) << warnings[0].message;
    };
    std::vector<BuildWarning> warnings;
    EXPECT_EQ(prepared(ExportMode::Player, BuildPlatform::Android, warnings), 24u);
    onlyMinSdkWarning(warnings);
    EXPECT_EQ(prepared(ExportMode::SourceCode, BuildPlatform::Linux, warnings), 24u);
    onlyMinSdkWarning(warnings);
    prepared(ExportMode::Player, BuildPlatform::Linux, warnings);
    EXPECT_TRUE(warnings.empty()) << "a desktop build declares no Android level";
    EXPECT_EQ(project.getAndroidProjectSettings().minSdk, 21u) << "a build never writes the project's own value";
    EXPECT_EQ(project.getAndroidProjectSettings().targetSdk, 30u);

    const SettingRow* row = SettingsRegistry::get().find("android.min_sdk");
    ASSERT_NE(row, nullptr);
    SettingsContext ctx;
    ctx.projectPtr = &project;
    std::string error;
    EXPECT_FALSE(row->set(ctx, mcp::Json(21), true, error));
    EXPECT_EQ(error, "must be between 24 and 100");
    EXPECT_EQ(project.getAndroidProjectSettings().minSdk, 21u) << "a refused value changes nothing";
    ASSERT_TRUE(row->set(ctx, mcp::Json(26), true, error)) << error;
    EXPECT_EQ(prepared(ExportMode::Player, BuildPlatform::Android, warnings), 26u);
    EXPECT_TRUE(warnings.empty());

    // an older editor's Build Profile overriding Min SDK below the floor still resolves, and builds at the floor
    BuildProfile profile;
    profile.name = "OldPhones";
    profile.platform = BuildPlatform::Android;
    profile.overrides["android.min_sdk"] = 21;
    std::vector<BuildWarning> profileWarnings;
    const std::shared_ptr<Project> snapshot = resolveBuildSettings(project, &profile, profileWarnings, error);
    ASSERT_TRUE(snapshot) << error;
    EXPECT_EQ(snapshot->getAndroidProjectSettings().minSdk, 21u);
    EXPECT_EQ(project.getAndroidProjectSettings().minSdk, 26u);
}

// what Google Play refuses, said by a release build (red before: both built without a word): a target
// API level below Play's minimum, a 32-bit ABI without its 64-bit one; a development build is quiet
TEST(AndroidPackage, ReleaseWarnsWhatGooglePlayRefuses) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "s3cret-store"), key("FAKE_KEY", "s3cret-key"), alias("FAKE_ALIAS", "game");
    android.useKeystore("game", "s3cret-store", "s3cret-key");
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_TRUE(android.warnings.empty()) << "the defaults are what Play takes";

    // the project's selection is what Play sees; this package holds the runtime's one ABI
    android.package.settings.targetSdk = platform::kGooglePlayMinTargetSdk - 1;
    android.package.settings.abiArmeabiV7a = true;
    android.package.abis = {"x86_64"};
    TestTempDir::write(android.dir / "sdk" / "platforms" / ("android-" + std::to_string(android.package.settings.targetSdk)) / "android.jar", "jar");
    ASSERT_TRUE(android.build()) << android.error;
    ASSERT_EQ(android.warnings.size(), 2u);
    EXPECT_EQ(android.warnings[0].code, "W-ANDROID-TARGET-SDK");
    EXPECT_NE(android.warnings[0].message.find("Target SDK"), std::string::npos) << android.warnings[0].message;
    EXPECT_EQ(android.warnings[1].code, "W-ANDROID-64-BIT");
    EXPECT_NE(android.warnings[1].message.find("armeabi-v7a without arm64-v8a"), std::string::npos) << android.warnings[1].message;

    android.package.debug = true;
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_TRUE(android.warnings.empty());
}

}  // namespace build_method_test

namespace build_method_test {

    // a release keystore signs the package, its passwords in files that do not outlive the build
    void expectReleaseKeystoreSigns(AndroidFormat format) {
        FakeAndroid android;
        ScopedVariable store("FAKE_STORE", "s3cret-store"), key("FAKE_KEY", "s3cret-key"), alias("FAKE_ALIAS", "game");
        android.useKeystore("game", "s3cret-store", "s3cret-key");
        android.package.format = format;
        ASSERT_TRUE(android.build()) << android.error;
        EXPECT_TRUE(android.warnings.empty());
        EXPECT_TRUE(fs::exists(android.package.output));
        const std::string tools = android.tools();
        const std::string keystore = (android.dir / "release.keystore").string();
        if (format == AndroidFormat::Apk) {
            EXPECT_NE(tools.find("--ks " + keystore + " --ks-key-alias game"), std::string::npos) << tools;
        } else {
            EXPECT_NE(tools.find("jarsigner -keystore " + keystore), std::string::npos) << tools;
            // an EC key has another signature algorithm: jarsigner picks the one that fits
            EXPECT_EQ(tools.find("-sigalg"), std::string::npos) << tools;
        }
        EXPECT_EQ(tools.find("s3cret"), std::string::npos) << "on a command line: " << tools;
        EXPECT_FALSE(fs::exists(android.package.workDir / ".ks-pass"));
        EXPECT_FALSE(fs::exists(android.package.workDir / ".key-pass"));
    }

}

namespace build_method_test {

TEST(AndroidSigning, AReleaseKeystoreSignsAnApk) {
    expectReleaseKeystoreSigns(AndroidFormat::Apk);
}

TEST(AndroidSigning, AReleaseKeystoreSignsABundleWithAnyKeyType) {
    expectReleaseKeystoreSigns(AndroidFormat::Aab);
}

TEST(AndroidSigning, ProtectionReadsTheCertificateBeforeTheBuildHasAWorkDirectory) {
    FakeAndroid android;
    android.useKeystore("game", "from-env", "key-from-env");
    android.package.workDir = fs::relative(android.dir / "preflight" / "android-signing");
    ScopedVariable trace("SIGNING_DIRS", (android.dir / "signing-dirs").string());
    writeTool(android.dir / "jdk" / "bin" / "keytool", R"SH(
pwd >> "$SIGNING_DIRS"
while [ $# -gt 0 ]; do
    case "$1" in
        -exportcert) export_cert=yes ;;
        -keystore|-storepass:file|-keypass:file) test -f "$2" || exit 1; shift ;;
        -file) file="$2"; shift ;;
    esac
    shift
done
if [ "$export_cert" = yes ]; then printf certificate > "$file"; else printf request > "$file"; fi
)SH");
    Sha256 sha;
    sha.update("certificate");
    const auto expected = sha.finish();
    for (int i = 0; i < 2; ++i) {
        Sha256::Digest digest{};
        bool bound = false;
        ASSERT_TRUE(platform::androidSigningCertificate(android.package, android.runner, android.warnings, digest, bound, android.error))
            << android.error;
        EXPECT_TRUE(bound);
        EXPECT_EQ(digest, expected);
    }
    std::ifstream in(android.dir / "signing-dirs");
    std::string first, second;
    for (int i = 0; i < 2; ++i) {
        auto& dir = i == 0 ? first : second;
        std::string exported;
        ASSERT_TRUE(std::getline(in, dir));
        ASSERT_TRUE(std::getline(in, exported));
        EXPECT_EQ(dir, exported);
        EXPECT_TRUE(fs::path(dir).is_absolute());
        EXPECT_FALSE(fs::exists(dir));
    }
    EXPECT_NE(first, second);
    EXPECT_FALSE(fs::exists(android.package.workDir));
}

TEST(AndroidSigning, TheEnvironmentGivesThePasswords) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "from-env"), key("FAKE_KEY", "key-from-env"), alias("FAKE_ALIAS", "game");
    ScopedVariable storePassword("JASPER_ANDROID_KS_PASS", "from-env"), keyPassword("JASPER_ANDROID_KEY_PASS", "key-from-env");
    android.useKeystore("game", "", "");
    EXPECT_TRUE(android.build()) << android.error;
}

TEST(AndroidSigning, AWrongPasswordOrAliasFailsBeforeAnyWorkAndClearly) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "right-store"), key("FAKE_KEY", "right-key"), alias("FAKE_ALIAS", "game");

    android.useKeystore("game", "wr0ng-store", "right-key");
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("password of the keystore"), std::string::npos) << android.error;
    EXPECT_EQ(android.error.find("wr0ng-store"), std::string::npos) << android.error;
    std::string tools = android.tools();
    EXPECT_EQ(tools.find("aapt2"), std::string::npos) << "no packaging before the key is known good: " << tools;
    EXPECT_EQ(tools.find("wr0ng-store"), std::string::npos) << tools;
    EXPECT_FALSE(fs::exists(android.package.workDir / ".ks-pass"));
    EXPECT_FALSE(fs::exists(android.package.output));

    android.useKeystore("game", "right-store", "wr0ng-key");
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("password of the key game"), std::string::npos) << android.error;
    EXPECT_NE(android.error.find("JASPER_ANDROID_KEY_PASS"), std::string::npos) << android.error;
    EXPECT_EQ(android.tools().find("wr0ng-key"), std::string::npos);

    android.useKeystore("gmae", "right-store", "right-key");
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("has no key named gmae"), std::string::npos) << android.error;

    android.useKeystore("game", "", "");
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("needs its password"), std::string::npos) << android.error;

    android.useKeystore("game", "right-store", "right-key");
    fs::remove(android.package.keystore);
    EXPECT_FALSE(android.build());
    EXPECT_NE(android.error.find("does not exist"), std::string::npos) << android.error;
}

}  // namespace build_method_test
#endif

// ---------------------------------------------------------------- iOS (S47 R4)

namespace build_method_test {

TEST(IosBuild, ChoosesAFullXcodeAndLeavesTheMacsSettingAlone) {
    const std::string tools = "/Library/Developer/CommandLineTools";
    const std::string active = "/Applications/Xcode.app/Contents/Developer";
    const std::vector<fs::path> none;
    // (generic_string: the macOS path the choice builds, whatever separator the host's fs::path joins with)
    const std::vector<fs::path> installed = {"/Applications/Xcode-16.app", "/Applications/Xcode.app", "/Applications/Xcode_26.app"};

    platform::XcodeChoice choice = platform::chooseXcode("", active, none);
    EXPECT_TRUE(choice.found());
    EXPECT_EQ(choice.developerDir.generic_string(), active);
    EXPECT_FALSE(choice.throughEnvironment);

    choice = platform::chooseXcode("/Elsewhere/Xcode.app/Contents/Developer", tools, installed);
    EXPECT_EQ(choice.developerDir.generic_string(), "/Elsewhere/Xcode.app/Contents/Developer") << "DEVELOPER_DIR wins";
    EXPECT_FALSE(choice.throughEnvironment) << "it is in the environment already";

    // xcode-select on the Command Line Tools, with an Xcode installed (the case that failed)
    choice = platform::chooseXcode("", tools, installed);
    EXPECT_TRUE(choice.found());
    EXPECT_EQ(choice.developerDir.generic_string(), "/Applications/Xcode.app/Contents/Developer");
    EXPECT_TRUE(choice.throughEnvironment);

    choice = platform::chooseXcode("", tools, {"/Applications/Xcode-16.app", "/Applications/Xcode_26.app"});
    EXPECT_EQ(choice.developerDir.generic_string(), "/Applications/Xcode_26.app/Contents/Developer");

    choice = platform::chooseXcode("", tools, none);
    EXPECT_FALSE(choice.found());
    EXPECT_NE(choice.missing.find("Command Line Tools"), std::string::npos) << choice.missing;
    EXPECT_FALSE(platform::chooseXcode("", "", none).found());
}

TEST(IosBuild, XcodeFailuresInWordsAUserCanActOn) {
    const auto describe = [](const std::string& log) { return platform::describeXcodeFailure("noise\n" + log + "\nmore noise", "ABCDE12345"); };
    EXPECT_NE(describe("error: Signing for \"Game\" requires a development team. Select a development team").find("Team ID"), std::string::npos);
    EXPECT_NE(describe("error: No Account for Team \"ABCDE12345\". Add a new account").find("Xcode > Settings > Accounts"), std::string::npos);
    EXPECT_NE(describe("error: No Accounts: Add a new account in Accounts settings.").find("ABCDE12345"), std::string::npos);
    EXPECT_NE(describe("error: No profiles for 'com.example.game' were found").find("provisioning profile"), std::string::npos);
    EXPECT_NE(describe("error: No signing certificate \"iOS Development\" found").find("certificate"), std::string::npos);
    EXPECT_NE(describe("You have not agreed to the Xcode license agreements.").find("licence"), std::string::npos);
    EXPECT_NE(describe("error: iOS 26.5 is not installed. Please download and install the platform").find("Components"), std::string::npos);
    EXPECT_NE(describe("xcode-select: error: tool 'xcodebuild' requires Xcode, but active developer directory").find("DEVELOPER_DIR"), std::string::npos);
    EXPECT_EQ(describe("error: something else"), "");
}

// The template links the player's library with -all_load, so it must name every framework the
// engine's code needs (a prebuilt game failed to link on CoreMedia), and no SDK it does not ship
TEST(IosBuild, ThePlayerTemplateLinksWhatTheEngineNeeds) {
    const auto read = [](const std::string& relative) {
        std::ifstream in(fs::path(JASPER_TEST_REPO_DIR) / relative, std::ios::binary);
        EXPECT_TRUE(in.good()) << relative;
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string template_ = read("engine/platform/apple/ios/player-template/JasperEnginePlayer.xcodeproj/project.pbxproj");
    const std::string cmake = read("engine/CMakeLists.txt");
    const std::string marker = "target_link_libraries(jasperengine PRIVATE \"-framework ";
    size_t checked = 0;
    for (size_t at = cmake.find(marker); at != std::string::npos; at = cmake.find(marker, at + 1)) {
        const std::string line = cmake.substr(at, cmake.find('\n', at) - at);
        for (size_t word = line.find("-framework "); word != std::string::npos; word = line.find("-framework ", word + 1)) {
            const size_t start = word + 11;
            const std::string name = line.substr(start, line.find('"', start) - start);
            EXPECT_NE(template_.find(name + ".framework in Frameworks"), std::string::npos) << name;
            checked++;
        }
    }
    EXPECT_GE(checked, 4u) << "the engine's framework list moved: " << marker;
    EXPECT_EQ(template_.find("GoogleMobileAds"), std::string::npos);
    EXPECT_EQ(cmake.find("JASPERENGINE_ADMOB"), std::string::npos) << "built-in AdMob is retired: no option, no SDK";
    // App Store Connect refuses an app whose required-reason APIs no privacy manifest declares
    EXPECT_NE(template_.find("PrivacyInfo.xcprivacy in Resources"), std::string::npos);
}

// no Xcode here: the Xcode project is the result, its settings filled in, and it says so
#ifndef __APPLE__
TEST(IosBuild, WithoutAMacTheXcodeProjectIsTheResult) {
    TestTempDir dir("ios-project");
    const fs::path runtime = dir / "runtime" / "ios";
    TestTempDir::write(runtime / "template" / "Info.plist", "<string>{{DISPLAY_NAME}}</string>");
    TestTempDir::write(runtime / "template" / "JasperEnginePlayer.xcodeproj" / "project.pbxproj",
                       "PRODUCT_BUNDLE_IDENTIFIER = {{BUNDLE_ID}}; DEVELOPMENT_TEAM = \"{{TEAM_ID}}\";");
    TestTempDir::write(runtime / "template" / "JasperEnginePlayer.xcodeproj" / "xcshareddata" / "xcschemes" / "JasperEnginePlayer.xcscheme",
                       "{{PRODUCT_NAME}}");
    TestTempDir::write(runtime / "JasperEnginePlayer.xcframework" / "Info.plist", "x");
    platform::IosProjectSettings settings;
    settings.appName = "Game";
    settings.displayName = "A & B";
    settings.bundleIdentifier = "com.example.game";
    settings.teamId = "ABCDE12345";
    settings.runtimeDir = runtime;
    settings.projectDir = dir / "project";
    CommandRunner runner;
    std::vector<fs::path> artifacts;
    std::vector<std::string> notes;
    std::vector<BuildWarning> warnings;
    std::string error;
    // staged first; the export adds the game's native plugins to the staged project, then builds it
    ASSERT_TRUE(platform::stageIosProject(settings, error)) << error;
    ASSERT_TRUE(platform::buildIosProject(settings, runner, []() { return false; }, artifacts, notes, warnings, error)) << error;
    ASSERT_EQ(artifacts.size(), 1u);
    EXPECT_EQ(artifacts.front().string(), (settings.projectDir / "JasperEnginePlayer.xcodeproj").string());
    ASSERT_EQ(notes.size(), 1u);
    EXPECT_NE(notes.front().find("a Mac with Xcode"), std::string::npos) << notes.front();
    EXPECT_EQ(notes.front().find("(a Mac with Xcode)"), std::string::npos) << "said once: " << notes.front();
    std::ifstream plist(settings.projectDir / "Info.plist");
    EXPECT_EQ(std::string((std::istreambuf_iterator<char>(plist)), std::istreambuf_iterator<char>()), "<string>A &amp; B</string>");
    std::ifstream pbxproj(settings.projectDir / "JasperEnginePlayer.xcodeproj" / "project.pbxproj");
    EXPECT_EQ(std::string((std::istreambuf_iterator<char>(pbxproj)), std::istreambuf_iterator<char>()),
              "PRODUCT_BUNDLE_IDENTIFIER = com.example.game; DEVELOPMENT_TEAM = \"ABCDE12345\";");
}
#endif

}  // namespace build_method_test

// S103: every Android build with native code is made in the editor (docs/specs/S103-android-compile-in-editor.md)

namespace build_method_test {

    BuildMethodChoice androidChoice(Project& project, BuildMethod method = BuildMethod::Auto) {
        ExportConfig config = configFor(BuildPlatform::Android);
        config.method = method;
        return Exporter::chooseBuildMethod(&project, config, nullptr);
    }

}

namespace build_method_test {

// R2, AC5: each NativeNeeds Android reason maps to its route (red before S103: no route, every
// Android reason was a reason to export the Android Studio project)
TEST(BuildMethod, AndroidReasonsTakeTheirRoute) {
    TestTempDir dir("build-method-route");
    auto project = projectIn(dir.path());
    EXPECT_EQ(androidChoice(*project).androidRoute, AndroidRoute::None) << "a prebuilt build has no route";

    // the fast route: C++ (scripts, native plugins), ProjectBuild.cmake, forced Compile
    EXPECT_EQ(androidChoice(*project, BuildMethod::Compile).androidRoute, AndroidRoute::Repack);
    TestTempDir::write(dir / "ProjectBuild.cmake", "# build\n");
    EXPECT_EQ(androidChoice(*project).androidRoute, AndroidRoute::Repack);
    fs::remove(dir / "ProjectBuild.cmake");
    TestTempDir::write(dir / "plugins/native/cpp/Steam.cpp", "int steam;\n");
    BuildMethodChoice choice = androidChoice(*project);
    EXPECT_EQ(choice.method, BuildMethod::Compile);
    EXPECT_EQ(choice.androidRoute, AndroidRoute::Repack);
    EXPECT_TRUE(choice.androidTemplateReasons.empty());
    TestTempDir::write(dir / "scripts/Player.cpp", "int player;\n");
    project->setScriptDirs({dir / "scripts"});
    EXPECT_EQ(androidChoice(*project).androidRoute, AndroidRoute::Repack);
    // the other platforms have no route
    EXPECT_EQ(Exporter::chooseBuildMethod(project.get(), linuxConfig(), nullptr).androidRoute, AndroidRoute::None);

    // the template route: whatever needs Gradle, with or without C++ beside it
    const std::pair<const char*, const char*> files[] = {
        {"plugins/native/android/java/com/me/Ads.java", "Java/Kotlin plugins"},
        {"plugins/native/android/Ads.kt", "Java/Kotlin plugins"},
        {"plugins/native/android/libs/sdk.aar", "Android plugin libraries"},
        {"plugins/native/android/libs/sdk.jar", "Android plugin libraries"},
        {"plugins/native/android/res/values/strings.xml", "Android plugin resources, manifest and R8 rules"},
        {"plugins/native/android/AndroidManifest.xml", "Android plugin resources, manifest and R8 rules"},
        {"plugins/native/android/proguard-rules.pro", "Android plugin resources, manifest and R8 rules"},
        {"plugins/native/android/google-services.json", "Gradle plugin config files"},
        {"plugins/native/android/agconnect-services.json", "Gradle plugin config files"},
    };
    for (const auto& [file, reason] : files) {
        TestTempDir::write(dir / file, "x\n");
        choice = androidChoice(*project);
        EXPECT_EQ(choice.androidRoute, AndroidRoute::Template) << file;
        ASSERT_EQ(choice.androidTemplateReasons.size(), 1u) << file;
        EXPECT_NE(choice.androidTemplateReasons.front().find(reason), std::string::npos) << choice.androidTemplateReasons.front();
        EXPECT_NE(choice.androidTemplateReasons.front().find(file), std::string::npos) << choice.androidTemplateReasons.front();
        fs::remove(dir / file);
    }
    AndroidProjectSettings& android = project->getAndroidProjectSettings();
    auto settingRoute = [&](const char* expected) {
        choice = androidChoice(*project);
        EXPECT_EQ(choice.androidRoute, AndroidRoute::Template) << expected;
        ASSERT_FALSE(choice.androidTemplateReasons.empty()) << expected;
        EXPECT_NE(choice.androidTemplateReasons.front().find(expected), std::string::npos) << choice.androidTemplateReasons.front();
        android = AndroidProjectSettings();
    };
    android.gradleDependencies = {"com.example:sdk:1.0"};
    settingRoute("android.gradle_dependencies");
    android.gradleRepositories = {"https://maven.example.com"};
    settingRoute("android.gradle_repositories");
    android.gradleProperties = {"android.useAndroidX=true"};
    settingRoute("android.gradle_properties");
    android.gradlePlugins = {"com.google.gms.google-services:4.4.2"};
    settingRoute("android.gradle_plugins");
    android.manifestXml = "<uses-permission android:name=\"android.permission.CAMERA\" tools:node=\"remove\"/>";
    settingRoute("android.manifest_xml uses tools: merge rules");
    android.manifestApplicationXml = "<meta-data android:name=\"k\" tools:replace=\"android:value\"/>";
    settingRoute("android.manifest_application_xml uses tools: merge rules");
    // a drop-in plugin folder's (R19-R22): its C++ takes the fast route, its Android code and its
    // plugin.yaml's SDKs the template route
    fs::remove_all(dir / "plugins");
    TestTempDir::write(dir / "plugins/native/AdMob/plugin.yaml", "schemaVersion: 1\nname: AdMob\n");
    TestTempDir::write(dir / "plugins/native/AdMob/cpp/Ads.cpp", "int ads;\n");
    choice = androidChoice(*project);
    EXPECT_EQ(choice.androidRoute, AndroidRoute::Repack);
    EXPECT_TRUE(hasReason(choice, "plugins/native/AdMob/cpp/Ads.cpp")) << (choice.reasons.empty() ? "" : choice.reasons.front());
    TestTempDir::write(dir / "plugins/native/AdMob/android/AdsPlugin.kt", "class AdsPlugin\n");
    choice = androidChoice(*project);
    EXPECT_EQ(choice.androidRoute, AndroidRoute::Template);
    EXPECT_TRUE(hasReason(choice, "plugins/native/AdMob/android/AdsPlugin.kt")) << (choice.reasons.empty() ? "" : choice.reasons.front());
    fs::remove(dir / "plugins/native/AdMob/android/AdsPlugin.kt");
    TestTempDir::write(dir / "plugins/native/AdMob/plugin.yaml",
                       "schemaVersion: 1\nname: AdMob\nandroid:\n  gradle_dependencies: [\"com.google.android.gms:play-services-ads:24.1.0\"]\n");
    choice = androidChoice(*project);
    EXPECT_EQ(choice.androidRoute, AndroidRoute::Template);
    EXPECT_TRUE(hasReason(choice, "play-services-ads:24.1.0")) << (choice.reasons.empty() ? "" : choice.reasons.back());
    fs::remove_all(dir / "plugins/native/AdMob");
    TestTempDir::write(dir / "plugins/native/cpp/Steam.cpp", "int steam;\n");
    // what the repack carries stays the fast route's
    android.extraPermissions = {"com.google.android.gms.permission.AD_ID"};
    android.manifestApplicationXml = "<meta-data android:name=\"k\" android:value=\"v\"/>";
    choice = androidChoice(*project);
    EXPECT_EQ(choice.androidRoute, AndroidRoute::Repack);
    EXPECT_TRUE(choice.androidTemplateReasons.empty());
    EXPECT_STREQ(androidRouteName(AndroidRoute::Repack), "repack");
    EXPECT_STREQ(androidRouteName(AndroidRoute::Template), "template");
}

// R3, D2: the native library is configured with the NDK's toolchain and the arguments the Gradle
// template passes, read from the one file both read
TEST(BuildMethod, AndroidNativeConfigureMatchesTheGradleTemplate) {
    const fs::path repo = JASPER_TEST_REPO_DIR;
    const std::vector<std::string> shared = androidnative::readCMakeArgs(repo / "engine/workspaces/androidstudio/cmake-args.txt");
    EXPECT_NE(std::find(shared.begin(), shared.end(), "-DANDROID_STL=c++_shared"), shared.end());
    EXPECT_NE(std::find(shared.begin(), shared.end(), "-DANDROID_SUPPORT_FLEXIBLE_PAGE_SIZES=ON"), shared.end());
    EXPECT_TRUE(std::none_of(shared.begin(), shared.end(), [](const std::string& arg) { return arg.empty() || arg[0] == '#'; }));
    const std::string gradle = TestTempDir::read(repo / "engine/workspaces/androidstudio/app/build.gradle");
    EXPECT_NE(gradle.find("cmake-args.txt"), std::string::npos) << "the Gradle template reads the same arguments";
    EXPECT_EQ(gradle.find("arguments \"-DANDROID_STL=c++_shared\""), std::string::npos) << "and repeats none of them";

    androidnative::NativeTools tools;
    tools.ndk = "/sdk/ndk/28.2.13676358";
    tools.toolchainFile = tools.ndk / "build/cmake/android.toolchain.cmake";
    tools.cmake = "/sdk/cmake/3.22.1/bin/cmake";
    tools.ninja = "/sdk/cmake/3.22.1/bin/ninja";
    tools.ndkRevision = "28.2.13676358";
    androidnative::Configure configure;
    configure.abi = "x86_64";
    configure.minSdk = 24;
    configure.sourceDir = "/tree";
    configure.buildDir = "/tree/build-android-x86_64";
    configure.sharedArgs = shared;
    configure.packageDirs["game-activity"] = "/tree/prefab-config/x86_64/game-activity";
    std::vector<std::string> argv = androidnative::configureArguments(tools, configure);
    auto has = [&argv](const std::string& arg) { return std::find(argv.begin(), argv.end(), arg) != argv.end(); };
    EXPECT_EQ(argv.front(), tools.cmake.string()) << "the pinned CMake, not one from PATH";
    EXPECT_TRUE(has("-DCMAKE_TOOLCHAIN_FILE=/sdk/ndk/28.2.13676358/build/cmake/android.toolchain.cmake"));
    EXPECT_TRUE(has("-DCMAKE_MAKE_PROGRAM=/sdk/cmake/3.22.1/bin/ninja"));
    EXPECT_TRUE(has("-DANDROID_ABI=x86_64"));
    EXPECT_TRUE(has("-DANDROID_PLATFORM=android-24"));
    EXPECT_TRUE(has("-DANDROID_STL=c++_shared"));
    EXPECT_TRUE(has("-DCMAKE_BUILD_TYPE=RelWithDebInfo")) << "the plugin's build type of a release variant";
    EXPECT_TRUE(has("-Dgame-activity_DIR=/tree/prefab-config/x86_64/game-activity"));
    EXPECT_FALSE(has("-DJASPERENGINE_DEVELOPMENT_BUILD=ON"));
    EXPECT_TRUE(std::none_of(argv.begin(), argv.end(), [](const std::string& a) { return a.rfind("-DJASPERENGINE_PREBUILT_ENGINE", 0) == 0; }));
    // a Development Build is the template's debug variant; an archive configures S102 R7's prebuilt mode
    configure.development = true;
    configure.prebuiltEngine = "/libs/android-x86_64-gles3-development";
    argv = androidnative::configureArguments(tools, configure);
    EXPECT_TRUE(has("-DJASPERENGINE_DEVELOPMENT_BUILD=ON"));
    EXPECT_TRUE(has("-DJASPERENGINE_HTMLUI_DEBUGGER=ON"));
    EXPECT_TRUE(has("-DJASPERENGINE_PREBUILT_ENGINE=/libs/android-x86_64-gles3-development"));
    // a tree of another ABI, NDK, minSdk or engine library is configured again
    const std::string kit = androidnative::kitId(tools, configure);
    configure.minSdk = 26;
    EXPECT_NE(androidnative::kitId(tools, configure), kit);

    EXPECT_EQ(androidnative::abiTriple("arm64-v8a"), "aarch64-linux-android");
    EXPECT_EQ(androidnative::abiTriple("armeabi-v7a"), "arm-linux-androideabi");
    EXPECT_EQ(androidnative::abiTriple("x86_64"), "x86_64-linux-android");
    EXPECT_EQ(androidnative::builtLibrary("/b").generic_string(), "/b/lib/libjasperengine-android.so");
}

// S102 R2, R5 for Android: each ABI finds its own archive by the archive's arch name (arm64-v8a ->
// arm64), and the build reports the ABIs together (S102 R12)
TEST(BuildMethod, AndroidAbisFindTheirArchivesAndReportTogether) {
    TestTempDir dir("android-enginelib");
    EngineLibraryEnvironment environment;
    environment.editorVersion = "v9.9.9";
    environment.releaseEditor = true;
    environment.variants = {{"full", "", {"physics3d", "physics2d", "htmlui"}}};
    static const char* const sha = "0000000000000000000000000000000000000000000000000000000000000000";
    environment.hashes = {{"enginelib-android-arm64-gles3-release", sha, 80ull << 20},
                          {"enginelib-android-x64-gles3-release", sha, 85ull << 20}};
    environment.installRoot = dir / "enginelibs";
    environment.probe = [](BuildPlatform platform, const toolchains::ProbeContext&) {
        std::vector<toolchains::Probe> probes;
        for (const std::string& tool : EngineLibrary::toolsFor(platform)) {
            toolchains::Probe probe;
            probe.tool = tool;
            probe.status = toolchains::Status::Ready;
            probes.push_back(probe);
        }
        return probes;
    };
    EngineLibraryInfo info;
    info.id = "android-arm64-gles3-release";
    info.engineVersion = "v9.9.9";
    info.flavour = "release";
    info.modules = {"physics3d", "physics2d", "htmlui"};
    info.backend = "gles3";
    info.buildType = "Release";
    info.cxxStandard = 20;
    info.toolchain.kind = "ndk";
    info.files["lib/libjasperengine.a"] = {sha256Hex(std::string("objects")), 7};
    TestTempDir::write(dir / "enginelibs" / info.id / "enginelib-info.json", info.toJson());
    TestTempDir::write(dir / "enginelibs" / info.id / "lib" / "libjasperengine.a", "objects");

    EngineLibraryRequest request;
    request.platform = BuildPlatform::Android;
    request.backend = "gles3";
    request.modules = {"physics3d"};
    request.arch = EngineLibrary::androidArch("arm64-v8a");
    EngineLibrarySelection selection = EngineLibrary::select(request, environment);
    EXPECT_EQ(selection.use, EngineLibraryUse::Prebuilt) << selection.summary();
    EXPECT_EQ(selection.id, "android-arm64-gles3-release");
    EXPECT_TRUE(selection.installed());
    // the ABI's own name names no archive (the mistake this guards)
    request.arch = "arm64-v8a";
    EXPECT_NE(EngineLibrary::select(request, environment).use, EngineLibraryUse::Prebuilt);
    // x86_64's is in the release, not installed: downloaded by the build
    request.arch = EngineLibrary::androidArch("x86_64");
    selection = EngineLibrary::select(request, environment);
    EXPECT_EQ(selection.id, "android-x64-gles3-release");
    EXPECT_EQ(selection.downloadBytes, 85ull << 20);

    std::string state, id;
    std::vector<std::string> reasons;
    androidEngineLibraryResult({{"arm64-v8a", true, "android-arm64-gles3-release", {}, ""}, {"x86_64", true, "android-x64-gles3-release", {}, ""}},
                               state, id, reasons);
    EXPECT_EQ(state, "prebuilt");
    EXPECT_EQ(id, "android-arm64-gles3-release, android-x64-gles3-release");
    EXPECT_TRUE(reasons.empty());
    androidEngineLibraryResult({{"arm64-v8a", true, "android-arm64-gles3-release", {}, ""}, {"x86_64", false, "", {}, "fingerprint mismatch: x"}},
                               state, id, reasons);
    EXPECT_EQ(state, "local");
    EXPECT_TRUE(id.empty());
    EXPECT_EQ(reasons, std::vector<std::string>{"x86_64: fingerprint mismatch: x"});
    androidEngineLibraryResult({{"x86_64", false, "", {}, ""}}, state, id, reasons);
    EXPECT_EQ(state, "local");
    EXPECT_EQ(reasons, std::vector<std::string>{"Compile Locally chosen"});
}

// R5: stripped with the flags of AGP's strip task; a release bundle's debug metadata where Play reads it
TEST(BuildMethod, AndroidLibrariesAreStrippedAsGradleStripsThem) {
    androidnative::NativeTools tools;
    tools.llvmStrip = "/ndk/bin/llvm-strip";
    tools.llvmObjcopy = "/ndk/bin/llvm-objcopy";
    EXPECT_EQ(androidnative::stripArguments(tools, "/b/lib.so", "/b/out/lib.so"),
              (std::vector<std::string>{"/ndk/bin/llvm-strip", "--strip-unneeded", "-o", "/b/out/lib.so", "/b/lib.so"}));
    EXPECT_EQ(androidnative::debugMetadataArguments(tools, "/b/lib.so", "/b/lib.so.dbg"),
              (std::vector<std::string>{"/ndk/bin/llvm-objcopy", "--only-keep-debug", "/b/lib.so", "/b/lib.so.dbg"}));
    EXPECT_EQ(androidnative::debugMetadataPath("arm64-v8a", "libjasperengine-android.so"),
              "com.android.tools.build.debugsymbols/arm64-v8a/libjasperengine-android.so.dbg");
}

// Project Settings > Android > Debug Symbols: the metadata a release App Bundle carries, made as AGP's
// ExtractNativeDebugMetadataTask makes it (full: --only-keep-debug into .dbg; symbol table: --strip-debug into .sym), and
// none for an APK, a Build And Run, a Development Build or the level none; the Gradle line the export and the template
// build write (red before: no level, every release bundle carried full .dbg metadata)
TEST(BuildMethod, AndroidDebugSymbolsLevelDecidesTheBundlesMetadata) {
    androidnative::NativeTools tools;
    tools.llvmObjcopy = "/ndk/bin/llvm-objcopy";
    EXPECT_EQ(androidnative::debugMetadataArguments(tools, "/b/lib.so", "/b/lib.so.dbg", "full"),
              (std::vector<std::string>{"/ndk/bin/llvm-objcopy", "--only-keep-debug", "/b/lib.so", "/b/lib.so.dbg"}));
    EXPECT_EQ(androidnative::debugMetadataArguments(tools, "/b/lib.so", "/b/lib.so.sym", "symbol_table"),
              (std::vector<std::string>{"/ndk/bin/llvm-objcopy", "--strip-debug", "/b/lib.so", "/b/lib.so.sym"}));
    EXPECT_EQ(androidnative::debugMetadataPath("x86_64", "libc++_shared.so", "symbol_table"),
              "com.android.tools.build.debugsymbols/x86_64/libc++_shared.so.sym");
    EXPECT_EQ(androidnative::debugMetadataPath("x86_64", "libc++_shared.so", "full"), "com.android.tools.build.debugsymbols/x86_64/libc++_shared.so.dbg");
    // level, development, App Bundle, Build And Run
    EXPECT_TRUE(androidnative::bundlesDebugMetadata("full", false, true, false));
    EXPECT_TRUE(androidnative::bundlesDebugMetadata("symbol_table", false, true, false));
    EXPECT_FALSE(androidnative::bundlesDebugMetadata("none", false, true, false));
    EXPECT_FALSE(androidnative::bundlesDebugMetadata("full", true, true, false)) << "a Development Build";
    EXPECT_FALSE(androidnative::bundlesDebugMetadata("full", false, false, false)) << "an APK";
    EXPECT_FALSE(androidnative::bundlesDebugMetadata("full", false, true, true)) << "Build And Run";
    EXPECT_EQ(androidnative::gradleDebugSymbolLevelLine("public"), androidnative::GRADLE_DEBUG_SYMBOL_LEVEL_LINE) << "an unknown level is full";
}

// W-ANDROID-SYMBOLS-SIZE: past either documented limit of a native debug symbols upload (800 MB, Play Console Help; 1.6 GB,
// developer.android.com), as neither says compressed or uncompressed; both sizes and both sources in the warning
TEST(BuildMethod, AndroidBundleSymbolsOverEitherLimitWarn) {
    using platform::bundleSymbolsSizeWarnings;
    EXPECT_TRUE(bundleSymbolsSizeWarnings(uint64_t{0}, uint64_t{0}).empty());
    EXPECT_TRUE(bundleSymbolsSizeWarnings(uint64_t{800'000'000}, uint64_t{1'600'000'000}).empty()) << "at the limits";
    EXPECT_EQ(bundleSymbolsSizeWarnings(uint64_t{800'000'001}, uint64_t{900'000'000}).size(), 1u) << "compressed over 800 MB";
    // a game port's bundle (their measurement): 613,313,106 bytes compressed, 2,350,778,972 uncompressed
    const std::vector<BuildWarning> port = bundleSymbolsSizeWarnings(uint64_t{613'313'106}, uint64_t{2'350'778'972});
    ASSERT_EQ(port.size(), 1u);
    EXPECT_EQ(port[0].code, "W-ANDROID-SYMBOLS-SIZE");
    for (const char* text : {"613.3 MB (613313106 bytes) compressed", "2350.8 MB (2350778972 bytes) uncompressed", "800 MB", "1.6 GB",
                             "answer/9848633", "developer.android.com/build/include-native-symbols", "neither says whether compressed or uncompressed",
                             "Debug Symbols", "Public", ".jasperengine/symbols"})
        EXPECT_NE(port[0].message.find(text), std::string::npos) << text << "\n" << port[0].message;
    // The warning reads only ZIP directory sizes. Mark the uncompressed size over 1.6 GB without a large fixture.
    TestTempDir dir("android-symbols-size");
    const fs::path bundle = dir / "game.aab";
    ZipWriter zip;
    std::string error;
    ASSERT_TRUE(zip.open(bundle, error)) << error;
    ASSERT_TRUE(zip.add("BUNDLE-METADATA/com.android.tools.build.debugsymbols/x86_64/libgame.so.dbg", "symbols", 7, false, error)) << error;
    ASSERT_TRUE(zip.finish(error)) << error;
    std::string bytes = TestTempDir::read(bundle);
    const size_t header = bytes.rfind("PK\x01\x02");
    ASSERT_NE(header, std::string::npos);
    ASSERT_GE(bytes.size() - header, 28u);
    bytes[header + 27] = '\x60';  // 0x60000007 bytes, little-endian at offset 24
    TestTempDir::write(bundle, bytes);
    ASSERT_EQ(bundleSymbolsSizeWarnings(std::vector<fs::path>{bundle}).size(), 1u);
    fs::rename(bundle, dir / "game.apk");
    EXPECT_TRUE(bundleSymbolsSizeWarnings(std::vector<fs::path>{dir / "game.apk", bundle}).empty());
}

// R4: GameActivity's and Swappy's prefab packages become the CMake packages find_package reads,
// for the build's ABI only
TEST(BuildMethod, AndroidPrefabPackagesImportEachModule) {
    TestTempDir dir("android-prefab");
    const fs::path prefab = dir / "aar" / "prefab";
    TestTempDir::write(prefab / "prefab.json", R"({"name": "game-activity", "schema_version": 2, "dependencies": []})");
    TestTempDir::write(prefab / "modules/game-activity_static/include/game-activity/GameActivity.h", "#pragma once\n");
    TestTempDir::write(prefab / "modules/game-activity_static/libs/android.x86_64/libgame-activity_static.a", "!<arch>\n");
    TestTempDir::write(prefab / "modules/game-activity_static/libs/android.arm64-v8a/libgame-activity_static.a", "!<arch>\n");
    TestTempDir::write(prefab / "modules/arm_only/include/a.h", "\n");
    TestTempDir::write(prefab / "modules/arm_only/libs/android.arm64-v8a/libarm_only.so", "\x7f" "ELF");
    androidnative::PrefabPackage package;
    std::string error;
    ASSERT_TRUE(androidnative::readPrefabPackage(prefab, package, error)) << error;
    EXPECT_EQ(package.name, "game-activity");
    std::map<std::string, fs::path> dirs;
    ASSERT_TRUE(androidnative::writePrefabConfig(package, "x86_64", dir / "out", dirs, error)) << error;
    ASSERT_EQ(dirs.count("game-activity"), 1u);
    const std::string config = TestTempDir::read(dirs["game-activity"] / "game-activityConfig.cmake");
    EXPECT_NE(config.find("add_library(game-activity::game-activity_static STATIC IMPORTED)"), std::string::npos) << config;
    EXPECT_NE(config.find("android.x86_64/libgame-activity_static.a"), std::string::npos) << config;
    EXPECT_EQ(config.find("android.arm64-v8a"), std::string::npos) << "another ABI's library: " << config;
    EXPECT_EQ(config.find("arm_only"), std::string::npos) << "a module without this ABI: " << config;
    EXPECT_TRUE(fs::is_regular_file(dirs["game-activity"] / "game-activityConfigVersion.cmake"));
    EXPECT_FALSE(androidnative::readPrefabPackage(dir / "aar", package, error)) << "not a prefab folder";

    // the template's pins, from Google's Maven
    ASSERT_EQ(androidnative::pinnedAars().size(), 2u);
    EXPECT_EQ(androidnative::mavenAarUrl(androidnative::pinnedAars()[0].coordinate),
              "https://dl.google.com/android/maven2/androidx/games/games-activity/3.0.5/games-activity-3.0.5.aar");
    EXPECT_NE(TestTempDir::read(fs::path(JASPER_TEST_REPO_DIR) / "engine/workspaces/androidstudio/app/build.gradle")
                  .find(std::string("\"") + androidnative::pinnedAars()[1].coordinate + "\""), std::string::npos)
        << "the AAR the template pins";
}

// #971: the frame-pacing AAR has no Java classes, so Swappy loaded SwappyDisplayManager from dex bytes with a class
// loader that knows no app library folder, and its System.loadLibrary(android.app.lib_name) logged an E line on every
// launch of every player (prebuilt and compiled share the player's dex). The app's own dex carries the class now:
// Swappy's activity class loader finds it first. Red before: no such source, no keep rule.
TEST(AndroidPackage, PlayerDexCarriesSwappysDisplayManager) {
    const fs::path repo = JASPER_TEST_REPO_DIR;
    const fs::path dir = repo / "engine/platform/android/java/com/google/androidgamesdk";
    const std::string source = TestTempDir::read(dir / "SwappyDisplayManager.java");
    ASSERT_FALSE(source.empty()) << "the class is not in the player's Java sources";
    // what Swappy 2.0.0's native side calls and registers (SwappyDisplayManager.cpp: <init>(JLandroid/app/Activity;)V,
    // setPreferredDisplayModeId(I)V, terminate()V; natives (J[J[I)V and (JJJJ)V)
    for (const char* member : {"package com.google.androidgamesdk;", "public SwappyDisplayManager(long cookie, Activity activity)",
                               "public void setPreferredDisplayModeId(final int modeId)", "public void terminate()",
                               "private native void nSetSupportedRefreshPeriods(long cookie,", "long[] refreshPeriods,",
                               "int[] modeIds);", "private native void nOnRefreshPeriodChanged(long cookie,", "long refreshPeriod,",
                               "long appOffset,", "long sfOffset);"})
        EXPECT_NE(source.find(member), std::string::npos) << member;
    // the copy matches the pinned AAR: a new pin means checking it again against the dex that AAR embeds
    EXPECT_NE(TestTempDir::read(dir / "README.jasper.md").find(std::string("`") + androidnative::pinnedAars()[1].coordinate + "`"),
              std::string::npos)
        << "README.jasper.md names " << androidnative::pinnedAars()[1].coordinate;
    EXPECT_TRUE(fs::is_regular_file(dir / "LICENSE"));
    // the player's Gradle project compiles that folder, and R8 keeps a class only native code names
    EXPECT_NE(TestTempDir::read(repo / "engine/workspaces/androidstudio/app/build.gradle").find("java.srcDirs = [jasperengineRootAbs+'/platform/android/java']"),
              std::string::npos);
    EXPECT_NE(TestTempDir::read(repo / "engine/workspaces/androidstudio/app/proguard-rules.pro")
                  .find("-keep class com.google.androidgamesdk.SwappyDisplayManager {*;}"),
              std::string::npos);
}

#ifndef _WIN32
// R6: the player template repacked with the editor-built libraries, the content at the assets
// root its library reads, and a release bundle's native debug metadata
TEST(AndroidPackage, CompiledLibrariesReplaceThePlayers) {
    FakeAndroid android;
    ScopedVariable store("FAKE_STORE", "android"), key("FAKE_KEY", "android"), alias("FAKE_ALIAS", "androiddebugkey");
    // the fake tools' package holds the content at the root
    std::string zipError;
    ZipWriter zip;
    ASSERT_TRUE(zip.open(android.dir / "package.zip", zipError)) << zipError;
    ASSERT_TRUE(zip.add("AndroidManifest.xml", "x", 1, true, zipError)) << zipError;
    for (const char* entry : {"assets/project.bin", "game_content/assets/project.bin"}) ASSERT_TRUE(zip.add(entry, "content", 7, false, zipError));
    ASSERT_TRUE(zip.finish(zipError)) << zipError;
    TestTempDir::write(android.dir / "built" / "libjasperengine-android.so", "game");
    TestTempDir::write(android.dir / "built" / "libc++_shared.so", "cxx");
    android.package.nativeLibraries["x86_64"] = {android.dir / "built" / "libjasperengine-android.so", android.dir / "built" / "libc++_shared.so"};
    android.package.contentFolder.clear();
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_TRUE(fs::is_regular_file(android.package.workDir / "assets" / "project.bin"));
    EXPECT_FALSE(fs::exists(android.package.workDir / "assets" / "game"));
    // the package's libraries: the built ones, not the runtime's
    ZipReader assembled;
    ASSERT_TRUE(assembled.open(android.package.workDir / "unaligned.apk", zipError)) << zipError;
    std::vector<uint8_t> bytes;
    ASSERT_TRUE(assembled.read("lib/x86_64/libjasperengine-android.so", bytes, zipError)) << zipError;
    EXPECT_EQ(std::string(bytes.begin(), bytes.end()), "game");
    EXPECT_TRUE(assembled.read("lib/x86_64/libc++_shared.so", bytes, zipError)) << zipError;

    android.package.format = AndroidFormat::Aab;
    android.package.output = android.dir / "out" / "Game.aab";
    TestTempDir::write(android.dir / "built" / "libjasperengine-android.so.dbg", "debug");
    const std::string where = androidnative::debugMetadataPath("x86_64", "libjasperengine-android.so");
    android.package.bundleMetadata[where] = android.dir / "built" / "libjasperengine-android.so.dbg";
    ASSERT_TRUE(android.build()) << android.error;
    EXPECT_NE(android.tools().find("--metadata-file=" + where + ":" + (android.dir / "built" / "libjasperengine-android.so.dbg").string()),
              std::string::npos) << android.tools();
}


// R2, R15, AC5: no Android reason sends the user to Android Studio any more (red before S103: "then
// Android Studio"); a missing managed tool fails the build with the command that installs it, and
// an NDK of another version in the environment is not taken (D4)
TEST(BuildMethod, AndroidNativeCodeBuildsInTheEditor) {
    TestTempDir dir("build-method-android");
    TestTempDir::write(dir / "game/plugins/native/cpp/Steam.cpp", "int steam;\n");
    auto project = projectIn(dir / "game");
    ScopedVariable toolchainsRoot("JASPER_TOOLCHAINS_DIR", (dir / "toolchains").string());
    // an SDK with another NDK where the environment points: never used on its own
    TestTempDir::write(dir / "user-sdk/ndk/27.0.12077973/source.properties", "Pkg.Revision = 27.0.12077973\n");
    ScopedVariable androidHome("ANDROID_HOME", (dir / "user-sdk").string());
    for (BuildMethod method : {BuildMethod::Auto, BuildMethod::Compile}) {
        Exporter exporter;
        ExportConfig config = configFor(BuildPlatform::Android);
        config.method = method;
        config.destinationDir = dir / "out";
        EXPECT_FALSE(exporter.exportProject(project.get(), config));
        const std::string error = exporter.getProgress().errorMessage;
        EXPECT_EQ(error.find("Android Studio"), std::string::npos) << error;
        EXPECT_EQ(error.find("Export source"), std::string::npos) << error;
        EXPECT_NE(error.find("jasperengine-editor toolchains install android"), std::string::npos) << error;
        EXPECT_NE(error.find("NDK"), std::string::npos) << error;
        EXPECT_EQ(exporter.getResult().androidRoute, AndroidRoute::Repack);
    }
}

#endif

}  // namespace build_method_test
