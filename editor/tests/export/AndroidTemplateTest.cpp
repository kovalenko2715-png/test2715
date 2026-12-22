// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// A source export's Android Studio project (docs/specs/S98-editor-tooling-gaps.md REQ-13 to REQ-17,
// F2; AC12, AC13, AC15): the Gradle template as the export writes it from Project Settings >
// Android. Read as text: Gradle itself runs in tools/build.sh android.

#include "support/ExporterTestAccess.h"
#include "support/TestTempDir.h"
#include "LogCapture.h"

#include "Exporter.h"
#include "export/ExportFiles.h"
#include "Project.h"
#include "Stream.h"
#include "Workspace.h"
#include "command/type/AndroidSettingsCmd.h"
#include "platform/AndroidPackager.h"
#include "settings/SettingsRegistry.h"

#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <regex>
#include <string>

namespace android_template_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using jasperengine::test::TestTempDir;


    const fs::path androidTemplateRepo = JASPER_TEST_REPO_DIR;
    const fs::path workspace = androidTemplateRepo / "engine" / "workspaces" / "androidstudio";

    std::unique_ptr<Project> androidTemplateProjectIn(const fs::path& root) {
        fs::create_directories(root / "assets");
        std::ofstream(root / "project.yaml") << "name: AndroidGame\nassetsDir: assets\nluaDir: assets\n";
        auto project = std::make_unique<Project>();
        project->setSkipProjectLock(true);
        EXPECT_TRUE(project->loadProject(root, false));
        return project;
    }

    // the export's Android Studio project: the template and MainActivity copied as copyEngine does,
    // then written from the project's settings; app/build.gradle's text
    std::string exportGradle(Project& project, const fs::path& target, std::string& error) {
        if (!exportfiles::mirrorTree(workspace, target / "workspaces" / "androidstudio", true, error)) return {};
        const fs::path java = fs::path("platform") / "android" / "java" / "com" / "jaspergameengine" / "jasperengine" / "MainActivity.java";
        fs::create_directories((target / java).parent_path());
        fs::copy_file(androidTemplateRepo / "engine" / java, target / java);
        Exporter exporter;
        if (!ExporterTestAccess::writeAndroidProjectSettings(exporter, &project, target, error)) return {};
        return TestTempDir::read(target / "workspaces" / "androidstudio" / "app" / "build.gradle");
    }

    // the text of a Gradle block opened by `header` (its braces counted)
    std::string block(const std::string& text, const std::string& header) {
        const size_t start = text.find(header);
        if (start == std::string::npos) return {};
        int depth = 0;
        for (size_t i = text.find('{', start); i < text.size(); i++) {
            if (text[i] == '{') depth++;
            else if (text[i] == '}' && --depth == 0) return text.substr(start, i + 1 - start);
        }
        return text.substr(start);
    }

}

namespace android_template_test {

using namespace android_template_test;

// red before REQ-13: no pattern, so AGP's default left out every folder starting with "_"
TEST(AndroidTemplate, IgnoreAssetsPatternKeepsUnderscoreDirs) {
    TestTempDir dir("android-template-pattern");
    auto project = androidTemplateProjectIn(dir / "game");
    std::string error;
    const std::string gradle = exportGradle(*project, dir / "export", error);
    ASSERT_FALSE(gradle.empty()) << error;
    EXPECT_NE(gradle.find(std::string("def jasperIgnoreAssets = '") + platform::kAndroidIgnoreAssetsPattern + "'"), std::string::npos) << gradle;
    EXPECT_NE(gradle.find("ignoreAssetsPattern = jasperIgnoreAssets"), std::string::npos) << gradle;
    EXPECT_EQ(std::string(platform::kAndroidIgnoreAssetsPattern).find("<dir>_*"), std::string::npos);
    // the prebuilt package leaves out the same names
    EXPECT_FALSE(platform::isIgnoredAndroidAsset("_Onboarding"));
    EXPECT_FALSE(platform::isIgnoredAndroidAsset("_glow.png"));
    EXPECT_TRUE(platform::isIgnoredAndroidAsset(".gitkeep"));
    EXPECT_TRUE(platform::isIgnoredAndroidAsset("Thumbs.db"));
    EXPECT_TRUE(platform::isIgnoredAndroidAsset("level.lua~"));
    EXPECT_TRUE(platform::isIgnoredAndroidAsset("CVS"));
    EXPECT_FALSE(platform::isIgnoredAndroidAsset("level.lua"));
    // and the build fails naming a file the package lost (the Gradle side of REQ-13)
    EXPECT_NE(gradle.find("jasperengineVerifyContent"), std::string::npos);
}

// red before REQ-14: the template had only a release build type, so AGP compiled debug at -O0
TEST(AndroidTemplate, DebugTypeBuildsOptimisedNative) {
    TestTempDir dir("android-template-debug");
    auto project = androidTemplateProjectIn(dir / "game");
    project->getAndroidProjectSettings().debugPackageSuffix = ".debug";
    std::string error;
    const std::string gradle = exportGradle(*project, dir / "export", error);
    ASSERT_FALSE(gradle.empty()) << error;
    const std::string debug = block(gradle, "        debug {");
    ASSERT_FALSE(debug.empty()) << gradle;
    EXPECT_NE(debug.find("applicationIdSuffix \".debug\""), std::string::npos) << debug;
    EXPECT_NE(debug.find("-DCMAKE_BUILD_TYPE=RelWithDebInfo"), std::string::npos) << debug;
    EXPECT_NE(debug.find("-DJASPERENGINE_DEVELOPMENT_BUILD=ON"), std::string::npos) << debug;

    // no suffix: the same package
    TestTempDir other("android-template-debug-plain");
    auto plain = androidTemplateProjectIn(other / "game");
    const std::string plainGradle = exportGradle(*plain, other / "export", error);
    EXPECT_EQ(plainGradle.find("applicationIdSuffix"), std::string::npos) << plainGradle;
}

// red before REQ-15: the release build was never signed with the project's keystore
TEST(AndroidTemplate, ReleaseSigningFromKeystore) {
    TestTempDir dir("android-template-signing");
    auto project = androidTemplateProjectIn(dir / "game");
    TestTempDir::write(dir / "game" / "keys" / "upload.jks", "not a real keystore");
    AndroidProjectSettings& android = project->getAndroidProjectSettings();
    android.keystorePath = "keys/upload.jks";
    android.keystoreAlias = "upload";
    std::string error;
    const std::string gradle = exportGradle(*project, dir / "export", error);
    ASSERT_FALSE(gradle.empty()) << error;
    const std::string signing = block(gradle, "    signingConfigs {");
    ASSERT_FALSE(signing.empty()) << gradle;
    EXPECT_NE(signing.find("storeFile file(\"" + (dir / "game" / "keys" / "upload.jks").generic_string() + "\")"), std::string::npos) << signing;
    EXPECT_NE(signing.find("storePassword System.getenv(\"JASPER_ANDROID_KS_PASS\")"), std::string::npos) << signing;
    EXPECT_NE(signing.find("keyAlias \"upload\""), std::string::npos) << signing;
    EXPECT_NE(signing.find("System.getenv(\"JASPER_ANDROID_KEY_PASS\")"), std::string::npos) << signing;
    const std::string release = block(gradle, "        release {\n            signingConfig");
    EXPECT_NE(release.find("signingConfig signingConfigs.release"), std::string::npos) << gradle;
    // the passwords are never written: only the variables' names
    EXPECT_EQ(std::regex_search(gradle, std::regex(R"((store|key)Password\s+["'])")), false) << gradle;

    // no keystore: unsigned (Android Studio signs it)
    TestTempDir other("android-template-unsigned");
    auto plain = androidTemplateProjectIn(other / "game");
    const std::string plainGradle = exportGradle(*plain, other / "export", error);
    EXPECT_EQ(plainGradle.find("signingConfig"), std::string::npos) << plainGradle;
}

// a source export says what Google Play refuses too (red before: it wrote the project without a word)
TEST(AndroidTemplate, ExportWarnsWhatGooglePlayRefuses) {
    TestTempDir dir("android-template-play");
    auto project = androidTemplateProjectIn(dir / "game");
    AndroidProjectSettings& android = project->getAndroidProjectSettings();
    android.targetSdk = platform::kGooglePlayMinTargetSdk - 1;
    android.abiArm64V8a = false;
    const fs::path target = dir / "export";
    std::string error;
    ASSERT_TRUE(exportfiles::mirrorTree(workspace, target / "workspaces" / "androidstudio", true, error)) << error;
    const fs::path java = fs::path("platform") / "android" / "java" / "com" / "jaspergameengine" / "jasperengine" / "MainActivity.java";
    fs::create_directories((target / java).parent_path());
    fs::copy_file(androidTemplateRepo / "engine" / java, target / java);
    Exporter exporter;
    ASSERT_TRUE(ExporterTestAccess::writeAndroidProjectSettings(exporter, project.get(), target, error)) << error;
    std::vector<std::string> codes;
    for (const BuildWarning& warning : exporter.getResult().warnings) codes.push_back(warning.code);
    EXPECT_EQ(codes, (std::vector<std::string>{"W-ANDROID-TARGET-SDK", "W-ANDROID-64-BIT"}));
}

// 32-bit x86 is no longer built (no player or export ships it): an old project's x86 is dropped
// with a warning, and one that kept x86 alone (it was on by default) exports x86_64 instead of
// failing for want of an architecture; set_project_settings refuses it, naming the ones left
TEST(AndroidTemplate, OldProjectsLoseX86WithAWarning) {
    struct Case { const char* architectures; const char* abis; size_t warnings; };
    const Case cases[] = {
        {"", "\"arm64-v8a\", \"armeabi-v7a\", \"x86_64\"", 0},
        {"{armeabi-v7a: false, arm64-v8a: false, x86_64: false}", "\"x86_64\"", 1},
        {"{x86: true, armeabi-v7a: false, x86_64: false}", "\"arm64-v8a\"", 1},
        {"{x86: false, armeabi-v7a: false}", "\"arm64-v8a\", \"x86_64\"", 0},
    };
    for (const Case& c : cases) {
        TestTempDir dir("android-template-x86");
        fs::create_directories(dir / "game" / "assets");
        std::ofstream(dir / "game" / "project.yaml") << "name: AndroidGame\nassetsDir: assets\nluaDir: assets\n"
            << (*c.architectures ? std::string("android:\n  architectures: ") + c.architectures + "\n" : std::string());
        jasperengine::test::LogCapture log;
        Project project;
        project.setSkipProjectLock(true);
        ASSERT_TRUE(project.loadProject(dir / "game", false)) << c.architectures;
        EXPECT_EQ(log.count(D_LOG_WARN, "x86 (32-bit) is no longer built"), c.warnings) << c.architectures;
        std::string error;
        const std::string gradle = exportGradle(project, dir / "export", error);
        ASSERT_FALSE(gradle.empty()) << c.architectures << ": " << error;
        EXPECT_NE(gradle.find(std::string("                abiFilters ") + c.abis + "\n"), std::string::npos) << c.architectures << "\n" << gradle;
        EXPECT_EQ(gradle.find("\"x86\""), std::string::npos) << c.architectures;
        EXPECT_EQ(YAML::Dump(Stream::encodeProject(&project)).find("x86:"), std::string::npos) << c.architectures;
    }

    TestTempDir dir("android-template-x86-setting");
    auto project = androidTemplateProjectIn(dir / "game");
    SettingsContext ctx;
    ctx.projectPtr = project.get();
    const SettingRow* row = SettingsRegistry::get().find("android.abis");
    ASSERT_NE(row, nullptr);
    std::string error;
    EXPECT_FALSE(row->set(ctx, mcp::Json::array({"arm64-v8a", "x86"}), false, error));
    EXPECT_EQ(error, "unknown ABI \"x86\"; use armeabi-v7a, arm64-v8a, x86_64");
    EXPECT_EQ(row->get(ctx), mcp::Json::array({"armeabi-v7a", "arm64-v8a", "x86_64"}));
}

// red before REQ-17: CMake was not pinned and the image installed no NDK or CMake
TEST(AndroidTemplate, PinsTheImagesNdkAndCMake) {
    const std::string gradle = TestTempDir::read(workspace / "app" / "build.gradle");
    const std::string docker = TestTempDir::read(androidTemplateRepo / "docker" / "android.Dockerfile");
    std::smatch ndk, cmake;
    ASSERT_TRUE(std::regex_search(gradle, ndk, std::regex(R"re(ndkVersion = "([0-9.]+)")re"))) << gradle;
    ASSERT_TRUE(std::regex_search(gradle, cmake, std::regex(R"re(\n\s+version = "([0-9.]+)")re"))) << gradle;
    EXPECT_NE(docker.find("ARG ANDROID_NDK=" + ndk[1].str()), std::string::npos) << docker;
    EXPECT_NE(docker.find("ARG ANDROID_CMAKE=" + cmake[1].str()), std::string::npos) << docker;
    EXPECT_NE(docker.find("\"ndk;${ANDROID_NDK}\" \"cmake;${ANDROID_CMAKE}\""), std::string::npos) << docker;
}

// a source export's manifest declares a game, so Android 16 keeps its orientation lock on large
// screens (red before: no appCategory); the template's own manifest says the same
TEST(AndroidTemplate, ManifestDeclaresAGame) {
    TestTempDir dir("android-template-category");
    auto project = androidTemplateProjectIn(dir / "game");
    std::string error;
    ASSERT_FALSE(exportGradle(*project, dir / "export", error).empty()) << error;
    const std::string manifest = TestTempDir::read(dir / "export" / "workspaces" / "androidstudio" / "app" / "src" / "main" / "AndroidManifest.xml");
    const size_t application = manifest.find("<application");
    const size_t category = manifest.find("android:appCategory=\"game\"");
    ASSERT_NE(category, std::string::npos) << manifest;
    EXPECT_GT(category, application);
    EXPECT_LT(category, manifest.find('>', application)) << manifest;
    const std::string base = TestTempDir::read(workspace / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_NE(base.find("android:appCategory=\"game\""), std::string::npos) << base;
}

// F2 (brought into scope): an App Bundle's content is the install-time asset pack game_content
TEST(AndroidTemplate, BundlesCarryTheInstallTimeAssetPack) {
    const std::string settings = TestTempDir::read(workspace / "settings.gradle");
    EXPECT_NE(settings.find("include ':game_content'"), std::string::npos) << settings;
    const std::string pack = TestTempDir::read(workspace / "game_content" / "build.gradle");
    EXPECT_NE(pack.find("apply plugin: 'com.android.asset-pack'"), std::string::npos) << pack;
    EXPECT_NE(pack.find(std::string("packName = \"") + platform::kAndroidContentPack + "\""), std::string::npos) << pack;
    EXPECT_NE(pack.find("deliveryType = \"install-time\""), std::string::npos) << pack;
    const std::string gradle = TestTempDir::read(workspace / "app" / "build.gradle");
    EXPECT_NE(gradle.find("assetPacks = [\":game_content\"]"), std::string::npos) << gradle;
    EXPECT_NE(gradle.find("jasperengineSyncAssetPack"), std::string::npos) << gradle;
}

// android.debugPackageSuffix (REQ-14, REQ-44, REQ-50): absent in old projects, a dot and one
// identifier through set_project_settings, kept by project.yaml, one undo step from the window
TEST(AndroidTemplate, DebugPackageSuffixSetting) {
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getAndroidProjectSettings().debugPackageSuffix, "");
    EXPECT_FALSE(Stream::encodeProject(&old)["android"]) << "the default writes nothing";

    TestTempDir dir("android-suffix-setting");
    auto project = androidTemplateProjectIn(dir / "game");
    SettingsContext ctx;
    ctx.projectPtr = project.get();
    const SettingRow* row = SettingsRegistry::get().find("android.debug_package_suffix");
    ASSERT_NE(row, nullptr);
    std::string error;
    for (const char* bad : {"dbg", ".1dbg", ".d-b", "."}) EXPECT_FALSE(row->set(ctx, mcp::Json(bad), false, error)) << bad;
    for (const char* good : {".dbg", ".debug", ".dev.local", ""}) EXPECT_TRUE(row->set(ctx, mcp::Json(good), false, error)) << good << ": " << error;
    ASSERT_TRUE(row->set(ctx, mcp::Json(".dbg"), true, error)) << error;

    const std::string yaml = YAML::Dump(Stream::encodeProject(project.get()));
    EXPECT_NE(yaml.find("debugPackageSuffix: .dbg"), std::string::npos) << yaml;
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.getAndroidProjectSettings().debugPackageSuffix, ".dbg");

    AndroidProjectSettings changed = project->getAndroidProjectSettings();
    changed.debugPackageSuffix = ".debug";
    AndroidSettingsCmd command(project.get(), changed);
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(project->getAndroidProjectSettings().debugPackageSuffix, ".debug");
    command.undo();
    EXPECT_EQ(project->getAndroidProjectSettings().debugPackageSuffix, ".dbg");
}

// Player > Android > End Process On Quit (android.endProcessOnQuit): on in old projects and by default
// (nothing written), off through set_project_settings, kept by project.yaml, one undo step; the
// jasperengine.endProcessOnQuit meta-data MainActivity reads, on every route: the prebuilt player's
// manifest, the source export's and Compile's, the Gradle workspace's (tools/build.sh android)
TEST(AndroidTemplate, EndProcessOnQuitSetting) {
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_TRUE(old.getAndroidProjectSettings().endProcessOnQuit);
    EXPECT_FALSE(Stream::encodeProject(&old)["android"]) << "the default writes nothing";

    TestTempDir dir("android-end-process-setting");
    auto project = androidTemplateProjectIn(dir / "game");
    SettingsContext ctx;
    ctx.projectPtr = project.get();
    const SettingRow* row = SettingsRegistry::get().find("android.end_process_on_quit");
    ASSERT_NE(row, nullptr);
    std::string error;
    ASSERT_TRUE(row->set(ctx, mcp::Json(false), true, error)) << error;
    const std::string yaml = YAML::Dump(Stream::encodeProject(project.get()));
    EXPECT_NE(yaml.find("endProcessOnQuit: false"), std::string::npos) << yaml;
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_FALSE(loaded.getAndroidProjectSettings().endProcessOnQuit);

    AndroidProjectSettings changed = project->getAndroidProjectSettings();
    changed.endProcessOnQuit = true;
    AndroidSettingsCmd command(project.get(), changed);
    ASSERT_TRUE(command.execute());
    EXPECT_TRUE(project->getAndroidProjectSettings().endProcessOnQuit);
    command.undo();
    EXPECT_FALSE(project->getAndroidProjectSettings().endProcessOnQuit);

    // the source export (and Compile): its manifest says it
    const std::string meta = "<meta-data android:name=\"jasperengine.endProcessOnQuit\" android:value=\"";
    ASSERT_FALSE(exportGradle(*project, dir / "export", error).empty()) << error;
    const std::string exported = TestTempDir::read(dir / "export" / "workspaces" / "androidstudio" / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_NE(exported.find(meta + "false\" />"), std::string::npos) << exported;

    // the prebuilt player's manifest, and a runtime of an older editor (no marker: MainActivity's default)
    const std::string templateText = TestTempDir::read(androidTemplateRepo / "engine" / "platform" / "android" / "player" / "AndroidManifest.template.xml");
    platform::AndroidPackage package;
    package.label = "Game";
    package.applicationId = "com.example.game";
    for (const bool on : {true, false}) {
        package.settings.endProcessOnQuit = on;
        std::string manifest;
        ASSERT_TRUE(platform::writeAndroidManifest(package, templateText, manifest, error)) << error;
        EXPECT_NE(manifest.find(meta + (on ? "true" : "false") + "\" />"), std::string::npos) << manifest;
        EXPECT_EQ(manifest.find("{{END_PROCESS_ON_QUIT}}"), std::string::npos);
    }
    std::string older = templateText;
    const size_t line = older.find("            <meta-data android:name=\"jasperengine.endProcessOnQuit\"");
    ASSERT_NE(line, std::string::npos);
    older.erase(line, older.find('\n', line) + 1 - line);
    std::string manifest;
    EXPECT_TRUE(platform::writeAndroidManifest(package, older, manifest, error)) << error;

    // the Gradle workspace (tools/build.sh android's ANDROID_END_PROCESS_ON_QUIT): on unless the variable says false
    const std::string base = TestTempDir::read(workspace / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_NE(base.find(meta + "${endProcessOnQuit}\" />"), std::string::npos) << base;
    const std::string gradle = TestTempDir::read(workspace / "app" / "build.gradle");
    EXPECT_NE(gradle.find("manifestPlaceholders = [endProcessOnQuit: System.getenv(\"JASPERENGINE_ANDROID_END_PROCESS_ON_QUIT\") ?: \"true\"]"),
              std::string::npos) << gradle;
}

// Project Settings > Android > Debug Symbols (android.debugSymbols): an old project without the key is full and writes
// nothing; an unknown word loads as full with a warning naming it; the settings row takes the three levels; one undo step;
// the Android Studio export builds its release bundle at the level (red before: no setting)
TEST(AndroidTemplate, DebugSymbolsSetting) {
    Project old;
    Stream::decodeProject(&old, YAML::Load("name: Old\n"), Workspace());
    EXPECT_EQ(old.getAndroidProjectSettings().debugSymbols, "full");
    EXPECT_FALSE(Stream::encodeProject(&old)["android"]) << "the default writes nothing";
    {
        jasperengine::test::LogCapture log;
        Project unknown;
        Stream::decodeProject(&unknown, YAML::Load("name: Odd\nandroid:\n  debugSymbols: public\n"), Workspace());
        EXPECT_EQ(unknown.getAndroidProjectSettings().debugSymbols, "full");
        EXPECT_EQ(log.count(D_LOG_WARN, "android.debugSymbols 'public' is not full, symbol_table or none: full is used"), 1u);
    }

    TestTempDir dir("android-debug-symbols-setting");
    auto project = androidTemplateProjectIn(dir / "game");
    SettingsContext ctx;
    ctx.projectPtr = project.get();
    const SettingRow* row = SettingsRegistry::get().find("android.debug_symbols");
    ASSERT_NE(row, nullptr);
    EXPECT_EQ(row->get(ctx), mcp::Json("full"));
    std::string error;
    EXPECT_FALSE(row->set(ctx, mcp::Json("public"), false, error));
    for (const char* level : {"full", "symbol_table", "none"}) EXPECT_TRUE(row->set(ctx, mcp::Json(level), false, error)) << level << ": " << error;
    ASSERT_TRUE(row->set(ctx, mcp::Json("symbol_table"), true, error)) << error;

    const std::string yaml = YAML::Dump(Stream::encodeProject(project.get()));
    EXPECT_NE(yaml.find("debugSymbols: symbol_table"), std::string::npos) << yaml;
    Project loaded;
    Stream::decodeProject(&loaded, YAML::Load(yaml), Workspace());
    EXPECT_EQ(loaded.getAndroidProjectSettings().debugSymbols, "symbol_table");

    const std::string gradle = exportGradle(*project, dir / "export", error);
    ASSERT_FALSE(gradle.empty()) << error;
    EXPECT_NE(block(gradle, "        release {").find("debugSymbolLevel = 'SYMBOL_TABLE'"), std::string::npos) << gradle;
    EXPECT_EQ(gradle.find("debugSymbolLevel = 'FULL'"), std::string::npos) << gradle;

    AndroidProjectSettings changed = project->getAndroidProjectSettings();
    changed.debugSymbols = "none";
    AndroidSettingsCmd command(project.get(), changed);
    ASSERT_TRUE(command.execute());
    EXPECT_EQ(project->getAndroidProjectSettings().debugSymbols, "none");
    command.undo();
    EXPECT_EQ(project->getAndroidProjectSettings().debugSymbols, "symbol_table");
}

}  // namespace android_template_test
