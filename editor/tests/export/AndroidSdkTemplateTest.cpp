// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The template route of an Android build with Android SDKs (docs/specs/S103-android-compile-in-editor.md R7-R12): the
// dependency-set fingerprint and its canonical document, the cache (verification, eviction, installing, the settings a
// sentinel moved), the sentinels, the Gradle diagnostics and the Gradle project the template is built from. Gradle
// itself runs in tools/ci/android_template_route.sh.

#include "support/TestTempDir.h"

#include "HostServices.h"
#include "Project.h"
#include "platform/AndroidPackager.h"
#include "platform/AndroidSdkTemplate.h"
#include "util/CommandRunner.h"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace android_sdk_template_test {

namespace fs = std::filesystem;
using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::platform::androidtemplate;
using jasperengine::test::TestTempDir;

    Inputs sdkInputs(const fs::path& project) {
        Inputs inputs;
        inputs.projectPath = project;
        inputs.settings.gradleDependencies = {"com.google.code.gson:gson:2.11.0"};
        inputs.settings.gradleRepositories = {"https://jitpack.io"};
        inputs.settings.gradlePlugins = {"com.google.gms.google-services:4.4.2"};
        inputs.settings.gradleProperties = {"android.enableJetifier=true"};
        inputs.settings.manifestApplicationXml = "<meta-data android:name=\"a\" android:value=\"b\" tools:replace=\"android:value\"/>";
        inputs.applicationId = "com.example.game";
        inputs.permissions = {"android.permission.INTERNET", "android.permission.VIBRATE"};
        inputs.tools = {"21.0.8", "9.6.0", "9.4.1", "35.0.0", "android-36", true};
        inputs.playerVersion = "1.0.0";
        inputs.playerSourcesSha256 = std::string(64, 'a');
        return inputs;
    }

    std::string fingerprint(const Inputs& inputs) {
        nlohmann::json document;
        std::string error;
        EXPECT_TRUE(depsDocument(inputs, document, error)) << error;
        return fingerprintOf(document);
    }

    // a template folder with a template.json, created at `created`
    fs::path makeTemplate(const fs::path& root, const std::string& fingerprint, const std::string& created) {
        const fs::path dir = root / fingerprint;
        TestTempDir::write(dir / "dex" / "classes.dex", "dex " + fingerprint);
        TestTempDir::write(dir / "res" / "stable-ids.txt", "com.example.game:string/app_name = 0x7f010000\n");
        std::string error;
        EXPECT_TRUE(writeTemplateJson(dir, {{"fingerprint", fingerprint}, {"created", created}}, error)) << error;
        return dir;
    }

TEST(AndroidDepsFingerprint, CanonicalJsonSortsKeysWithoutWhitespace) {
    const nlohmann::json document = nlohmann::json::parse(R"({ "b": [2, 1], "a": { "z": "é", "y": true } })");
    EXPECT_EQ(canonicalJson(document), "{\"a\":{\"y\":true,\"z\":\"é\"},\"b\":[2,1]}");
    // the same document read in another key order is the same text, so the same fingerprint
    EXPECT_EQ(fingerprintOf(document), fingerprintOf(nlohmann::json::parse(R"({"a":{"y":true,"z":"é"},"b":[2,1]})")));
    EXPECT_EQ(fingerprintOf(document).size(), 64u);
}

TEST(AndroidDepsFingerprint, OrderAndLineEndsDoNotChangeIt) {
    TestTempDir dir("android-deps");
    Inputs a = sdkInputs(dir.path());
    Inputs b = a;
    b.permissions = {"android.permission.VIBRATE", "android.permission.INTERNET", "android.permission.VIBRATE"};
    b.settings.manifestApplicationXml = "\r\n" + a.settings.manifestApplicationXml + "\r\n";
    b.settings.gradleDependencies = {"  com.google.code.gson:gson:2.11.0 ", ""};
    EXPECT_EQ(fingerprint(a), fingerprint(b));
}

TEST(AndroidDepsFingerprint, EverySdkInputChangesIt) {
    TestTempDir dir("android-deps");
    TestTempDir::write(dir / "plugins/native/android/Ads.kt", "object Ads");
    const Inputs base = sdkInputs(dir.path());
    const std::string before = fingerprint(base);
    const std::vector<std::pair<std::string, std::function<void(Inputs&)>>> changes = {
        {"a Maven version", [](Inputs& i) { i.settings.gradleDependencies = {"com.google.code.gson:gson:2.12.0"}; }},
        {"a repository", [](Inputs& i) { i.settings.gradleRepositories.push_back("https://maven.example.com"); }},
        {"a Gradle plugin", [](Inputs& i) { i.settings.gradlePlugins = {"com.google.gms.google-services:4.4.3"}; }},
        {"a Gradle property", [](Inputs& i) { i.settings.gradleProperties = {"android.enableJetifier=false"}; }},
        {"the manifest XML", [](Inputs& i) { i.settings.manifestXml = "<uses-feature android:name=\"x\"/>"; }},
        {"the application XML", [](Inputs& i) { i.settings.manifestApplicationXml.clear(); }},
        {"the plugin folders' merged result", [](Inputs& i) { i.pluginInputs = {{"plugin/AdsKit/plugin.yaml", std::string(64, 'b')}}; }},
        {"the application id", [](Inputs& i) { i.applicationId = "com.example.other"; }},
        {"minSdk", [](Inputs& i) { i.settings.minSdk = 26; }},
        {"targetSdk", [](Inputs& i) { i.settings.targetSdk = 35; }},
        {"a permission", [](Inputs& i) { i.permissions.push_back("android.permission.CAMERA"); }},
        {"the ASTC feature", [](Inputs& i) { i.astc = false; }},
        {"allowBackup", [](Inputs& i) { i.settings.allowBackup = false; }},
        {"End Process On Quit", [](Inputs& i) { i.settings.endProcessOnQuit = false; }},
        {"the build type", [](Inputs& i) { i.development = true; }},
        {"the JDK", [](Inputs& i) { i.tools.jdk = "21.0.9"; }},
        {"Gradle", [](Inputs& i) { i.tools.gradle = "9.7.0"; }},
        {"AGP", [](Inputs& i) { i.tools.agp = "9.5.0"; }},
        {"the build-tools", [](Inputs& i) { i.tools.buildTools = "36.0.0"; }},
        {"an unpinned tool", [](Inputs& i) { i.tools.pinned = false; }},
        {"the editor version", [](Inputs& i) { i.playerVersion = "1.0.1"; }},
        {"the player's sources", [](Inputs& i) { i.playerSourcesSha256 = std::string(64, 'c'); }},
        {"a setting a sentinel moved", [](Inputs& i) { i.moved["label"] = "My Game"; }},
    };
    for (const auto& [what, change] : changes) {
        Inputs changed = base;
        change(changed);
        EXPECT_NE(fingerprint(changed), before) << what << " is an input (S103 R7)";
    }
    // a plugin file's bytes
    TestTempDir::write(dir / "plugins/native/android/Ads.kt", "object Ads { fun show() {} }");
    EXPECT_NE(fingerprint(base), before) << "the Kotlin source is an input";
}

TEST(AndroidDepsFingerprint, PerBuildValuesLeaveItAlone) {
    TestTempDir dir("android-deps");
    TestTempDir::write(dir / "plugins/native/android/Ads.kt", "object Ads");
    const Inputs base = sdkInputs(dir.path());
    const std::string before = fingerprint(base);
    // what the repack applies (S103 R7: "Nothing else is an input")
    Inputs changed = base;
    changed.settings.versionCode = 42;
    changed.settings.versionName = "4.2";
    changed.settings.applicationName = "Another Label";
    changed.settings.launcherIcon = "icons/new.png";
    changed.settings.adaptiveIconForeground = "icons/fg.png";
    changed.settings.abiX86_64 = !changed.settings.abiX86_64;
    changed.settings.abiArmeabiV7a = !changed.settings.abiArmeabiV7a;
    changed.settings.fullscreen = !changed.settings.fullscreen;
    changed.settings.packageFormat = "apk";
    changed.settings.keystorePath = "release.keystore";
    changed.settings.keystoreAlias = "release";
    EXPECT_EQ(fingerprint(changed), before);
    // a README in the plugin folder compiles nothing; scenes, Lua and C++ are not read at all
    TestTempDir::write(dir / "plugins/native/android/README.md", "notes");
    TestTempDir::write(dir / "lua/main.lua", "print(1)");
    TestTempDir::write(dir / "scripts/Game.cpp", "int x;");
    EXPECT_EQ(fingerprint(base), before);
}

// Debug Symbols acts inside Gradle (the SDKs' libraries' metadata in a release template): another level is another
// template; at its default the document is the one a project had before the setting, so no template is rebuilt; a
// Development Build's template has no release metadata (red before: no level in the document)
TEST(AndroidDepsFingerprint, DebugSymbolsLevelEntersOnlyAwayFromFull) {
    TestTempDir dir("android-deps-symbols");
    const Inputs base = sdkInputs(dir.path());
    ASSERT_EQ(base.settings.debugSymbols, "full");
    nlohmann::json document;
    std::string error;
    ASSERT_TRUE(depsDocument(base, document, error)) << error;
    EXPECT_FALSE(document["build"].contains("debug_symbol_level")) << document.dump();
    const std::string before = fingerprintOf(document);
    Inputs symbolTable = base;
    symbolTable.settings.debugSymbols = "symbol_table";
    Inputs none = base;
    none.settings.debugSymbols = "none";
    EXPECT_NE(fingerprint(symbolTable), before);
    EXPECT_NE(fingerprint(none), before);
    EXPECT_NE(fingerprint(none), fingerprint(symbolTable));
    Inputs development = base;
    development.development = true;
    Inputs developmentNone = development;
    developmentNone.settings.debugSymbols = "none";
    EXPECT_EQ(fingerprint(developmentNone), fingerprint(development));
}

TEST(AndroidDepsFingerprint, ChangedInputsNameWhatDiffers) {
    TestTempDir dir("android-deps");
    Inputs a = sdkInputs(dir.path());
    Inputs b = a;
    b.settings.minSdk = 26;
    b.settings.gradleDependencies.push_back("com.squareup.okio:okio:3.9.0");
    nlohmann::json da, db;
    std::string error;
    ASSERT_TRUE(depsDocument(a, da, error));
    ASSERT_TRUE(depsDocument(b, db, error));
    EXPECT_EQ(changedInputs(da, db), (std::vector<std::string>{"android.gradle_dependencies", "build.min_sdk"}));
    EXPECT_TRUE(changedInputs(da, da).empty());
}

// #1133, #1032: the template's manifest declares what a Gradle project of the game does, so a change of what the code
// or the settings need rebuilds it (red before: only the ticked permissions, so no INTERNET for Http, Internet Access
// require or a Development Build, no VIBRATE for System.vibrate)
TEST(AndroidTemplateInputs, PermissionsAreWhatTheCodeAndSettingsNeed) {
    TestTempDir dir("android-template-permissions");
    TestTempDir::write(dir / "project.yaml", "name: NetGame\nassetsDir: assets\nluaDir: lua\n");
    TestTempDir::write(dir / "assets" / "readme.txt", "assets");
    TestTempDir::write(dir / "lua" / "Shake.lua", "local Shake = {}\nfunction Shake.hit() System.vibrate(40) end\nreturn Shake\n");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir.path(), false));
    auto permissions = [&project](bool development) {
        Inputs inputs;
        std::string error;
        // its result also needs the editor's Android player sources beside the binary, which a test has not: the
        // permissions are read before them
        (void)projectInputs(project, project, development, ToolVersions(), inputs, error);
        return inputs.permissions;
    };
    const std::vector<std::string> vibrate = {"android.permission.VIBRATE"};
    const std::vector<std::string> online = {"android.permission.INTERNET", "android.permission.ACCESS_NETWORK_STATE", "android.permission.VIBRATE"};
    EXPECT_EQ(permissions(false), vibrate);
    EXPECT_EQ(permissions(true), online) << "a Development Build's remote console";
    project.getAndroidProjectSettings().internetAccess = AndroidInternetAccess::Require;
    EXPECT_EQ(permissions(false), online) << "Internet Access require";
    project.getAndroidProjectSettings().internetAccess = AndroidInternetAccess::Auto;
    TestTempDir::write(dir / "lua" / "Scores.lua", "local H = Http\nreturn { send = function(s) H.post(\"https://scores.example.com\", {score = s}) end }\n");
    EXPECT_EQ(permissions(false), online) << "Http in a script";
}

TEST(AndroidTemplateCache, VerifyAcceptsAnIntactTemplateAndRefusesAChangedOne) {
    TestTempDir dir("android-cache");
    const fs::path t = makeTemplate(dir.path(), std::string(64, '1'), "2026-11-29T10:00:00.000Z");
    EXPECT_EQ(verifyTemplate(t), "");
    TestTempDir::write(t / "dex" / "classes.dex", "tampered");
    EXPECT_NE(verifyTemplate(t).find("dex/classes.dex"), std::string::npos);
}

TEST(AndroidTemplateCache, VerifyRefusesMissingAndAddedFiles) {
    TestTempDir dir("android-cache");
    const fs::path t = makeTemplate(dir.path(), std::string(64, '1'), "2026-11-29T10:00:00.000Z");
    TestTempDir::write(t / "dex" / "classes2.dex", "added");
    EXPECT_NE(verifyTemplate(t).find("classes2.dex is not listed"), std::string::npos);
    fs::remove(t / "dex" / "classes2.dex");
    fs::remove(t / "res" / "stable-ids.txt");
    EXPECT_NE(verifyTemplate(t).find("res/stable-ids.txt is missing"), std::string::npos);
    fs::remove(t / "template.json");
    EXPECT_EQ(verifyTemplate(t), "no template.json");
}

TEST(AndroidTemplateCache, EvictionKeepsTheThreeNewest) {
    TestTempDir dir("android-cache");
    std::vector<fs::path> templates;
    for (int i = 0; i < 5; i++)
        templates.push_back(makeTemplate(dir.path(), std::string(64, static_cast<char>('a' + i)), "2026-11-29T10:00:0" + std::to_string(i) + ".000Z"));
    // the current one is kept whatever its age; with it, the two newest others
    const std::vector<fs::path> removed = evictTemplates(dir.path(), KEEP_TEMPLATES, std::string(64, 'a'));
    EXPECT_EQ(removed.size(), 2u);
    EXPECT_TRUE(fs::exists(templates[0])) << "the template in use";
    EXPECT_FALSE(fs::exists(templates[1]));
    EXPECT_FALSE(fs::exists(templates[2]));
    EXPECT_TRUE(fs::exists(templates[3]));
    EXPECT_TRUE(fs::exists(templates[4]));
    // nothing else in the cache is a template to evict
    TestTempDir::write(dir / "moved.json", "{}");
    TestTempDir::write(dir / "notes" / "x.txt", "x");
    EXPECT_TRUE(evictTemplates(dir.path(), KEEP_TEMPLATES, std::string(64, 'a')).empty());
}

TEST(AndroidTemplateCache, InstallPutsAStagedTemplateInPlaceAndReplacesADamagedOne) {
    TestTempDir dir("android-cache");
    const std::string fingerprint(64, 'f');
    const fs::path staged = makeTemplate(dir.path() / ".staging-1", "template", "2026-11-29T10:00:00.000Z");
    std::string error;
    ASSERT_TRUE(installTemplate(staged, dir.path(), fingerprint, error)) << error;
    EXPECT_EQ(verifyTemplate(dir.path() / fingerprint), "");
    EXPECT_FALSE(fs::exists(staged));
    // a damaged one of the same fingerprint is replaced by the next complete build
    TestTempDir::write(dir.path() / fingerprint / "dex" / "classes.dex", "damaged");
    const fs::path again = makeTemplate(dir.path() / ".staging-2", "template", "2026-11-29T11:00:00.000Z");
    ASSERT_TRUE(installTemplate(again, dir.path(), fingerprint, error)) << error;
    EXPECT_EQ(verifyTemplate(dir.path() / fingerprint), "");
}

TEST(AndroidTemplateCache, MovedSettingsArePerDependencySet) {
    TestTempDir dir("android-cache");
    std::string error;
    EXPECT_TRUE(movedSettings(dir.path(), "base1").empty());
    ASSERT_TRUE(recordMovedSettings(dir.path(), "base1", {{"orientation", "an SDK's activity"}}, error)) << error;
    ASSERT_TRUE(recordMovedSettings(dir.path(), "base1", {{"keep_screen_on", "a rule"}}, error)) << error;
    const std::map<std::string, std::string> moved = movedSettings(dir.path(), "base1");
    EXPECT_EQ(moved, (std::map<std::string, std::string>{{"keep_screen_on", "a rule"}, {"orientation", "an SDK's activity"}}));
    EXPECT_TRUE(movedSettings(dir.path(), "base2").empty());
}

TEST(AndroidTemplateSentinels, AMergeRuleThatReplacedOneIsNamed) {
    const std::string intact =
        "<manifest><application android:label=\"JE_SENTINEL_LABEL\" android:icon=\"@mipmap/ic_launcher_game\">\n"
        "<activity android:name=\"com.jaspergameengine.jasperengine.MainActivity\" android:label=\"JE_SENTINEL_LABEL\" "
        "android:theme=\"@style/JasperSentinelTheme\">\n"
        "<meta-data android:name=\"jasperengine.fullscreen\" android:value=\"JE_SENTINEL_FULLSCREEN\" />\n"
        "<meta-data android:name=\"jasperengine.keepScreenOn\" android:value=\"JE_SENTINEL_KEEP_SCREEN_ON\" />\n"
        "</activity></application></manifest>\n";
    const std::vector<std::string> all = {SETTING_LABEL, SETTING_FULLSCREEN, SETTING_KEEP_SCREEN_ON, SETTING_ORIENTATION};
    EXPECT_TRUE(missingSentinels(intact, all).empty());
    std::string replaced = intact;
    replaced.replace(replaced.find("android:label=\"JE_SENTINEL_LABEL\""), 33, "android:label=\"SDK\" tools:replace=\"android:label\"");
    const auto missing = missingSentinels(replaced, all);
    ASSERT_EQ(missing.size(), 1u);
    EXPECT_NE(missing.at(SETTING_LABEL).find("tools:replace=\"android:label\""), std::string::npos);
    std::string oriented = intact;
    oriented.insert(oriented.find("android:theme"), "android:screenOrientation=\"portrait\" ");
    EXPECT_EQ(missingSentinels(oriented, all).count(SETTING_ORIENTATION), 1u);
    // a moved setting is not looked for
    EXPECT_TRUE(missingSentinels(replaced, {SETTING_FULLSCREEN, SETTING_KEEP_SCREEN_ON}).empty());
}

TEST(AndroidTemplateSentinels, TheRepackWritesTheBuildsValuesThere) {
    const std::string merged =
        "<application android:label=\"JE_SENTINEL_LABEL\">\n"
        "<activity android:name=\"com.jaspergameengine.jasperengine.MainActivity\" android:label=\"JE_SENTINEL_LABEL\" "
        "android:theme=\"@style/JasperSentinelTheme\">\n"
        "<meta-data android:name=\"jasperengine.fullscreen\" android:value=\"JE_SENTINEL_FULLSCREEN\" />\n"
        "<meta-data android:name=\"jasperengine.keepScreenOn\" android:value=\"JE_SENTINEL_KEEP_SCREEN_ON\" />\n";
    platform::AndroidPackage package;
    package.label = "Tom & Jerry";
    package.settings.fullscreen = false;
    package.presentation.keepScreenOn = true;
    std::string manifest, error;
    ASSERT_TRUE(platform::writeTemplateManifest(package, merged, {SETTING_LABEL, SETTING_FULLSCREEN, SETTING_KEEP_SCREEN_ON, SETTING_ORIENTATION},
                                                manifest, error))
        << error;
    EXPECT_EQ(manifest.find("JE_SENTINEL"), std::string::npos);
    EXPECT_EQ(manifest.find("JasperSentinelTheme"), std::string::npos);
    EXPECT_NE(manifest.find("android:label=\"Tom &amp; Jerry\""), std::string::npos);
    EXPECT_NE(manifest.find("android:theme=\"@style/AppThemeWindowed\""), std::string::npos);
    EXPECT_NE(manifest.find("android:value=\"true\""), std::string::npos);
    // a template whose sentinel is gone is refused, never silently patched
    std::string broken = merged;
    broken.replace(broken.find("JE_SENTINEL_FULLSCREEN"), 22, "true");
    EXPECT_FALSE(platform::writeTemplateManifest(package, broken, {SETTING_FULLSCREEN}, manifest, error));
    EXPECT_NE(error.find("Rebuild Android Template"), std::string::npos);
}

TEST(AndroidTemplateGradle, DiagnosticsNameTheFileAndLine) {
    EXPECT_EQ(gradleDiagnostic("e: file:///p/plugins/native/android/Ads.kt:12:5 Unresolved reference 'show'."),
              "/p/plugins/native/android/Ads.kt:12: error: Unresolved reference 'show'.");
    EXPECT_EQ(gradleDiagnostic("/p/plugins/native/android/Pay.java:7: error: ';' expected"), "/p/plugins/native/android/Pay.java:7: error: ';' expected");
    EXPECT_EQ(gradleDiagnostic("/p/app/src/main/AndroidManifest.xml:21:9-60 Error:"), "/p/app/src/main/AndroidManifest.xml:21: error: ");
    EXPECT_EQ(gradleDiagnostic("ERROR: /p/res/values/strings.xml:3: AAPT: error: unescaped apostrophe."),
              "/p/res/values/strings.xml:3: error: AAPT: error: unescaped apostrophe.");
    EXPECT_EQ(gradleDiagnostic("   > Could not find com.example:missing:1.0."), "cannot resolve com.example:missing:1.0");
    EXPECT_EQ(gradleDiagnostic("       - https://dl.google.com/dl/android/maven2/com/example/missing/1.0/missing-1.0.pom"),
              "  searched https://dl.google.com/dl/android/maven2/com/example/missing/1.0/missing-1.0.pom");
    EXPECT_EQ(gradleDiagnostic("> Task :app:compileReleaseKotlin"), "");
    EXPECT_EQ(gradleDiagnostic("w: file:///p/A.kt:1:1 deprecated"), "");
}

// A game port's Android build: the Gradle daemon ran out of the template's 1536 MiB heap after lint, and the export's
// error did not say so. The lines that say a JVM of the build ran out of memory (the port's, and Gradle's own)
TEST(AndroidTemplateGradle, MemoryLinesNameTheirCause) {
    for (const char* heap : {"java.lang.OutOfMemoryError: Java heap space",
                             "Exception in thread \"Daemon worker\" java.lang.OutOfMemoryError: GC overhead limit exceeded",
                             "Expiring Daemon because JVM heap space is exhausted",
                             "Gradle build daemon has been stopped: since the JVM garbage collector is thrashing",
                             "The Daemon will expire immediately since the JVM garbage collector is thrashing.",
                             "The Daemon will expire after the build after running out of JVM memory."}) {
        EXPECT_EQ(gradleMemoryFailure(heap), "heap") << heap;
    }
    EXPECT_EQ(gradleMemoryFailure("java.lang.OutOfMemoryError: Metaspace"), "metaspace");
    EXPECT_EQ(gradleMemoryFailure("e: Not enough memory to run compilation. Try to increase it via 'gradle.properties':"), "kotlin");
    EXPECT_EQ(gradleMemoryFailure("Gradle build daemon disappeared unexpectedly (it may have been killed or may have crashed)"), "killed");
    for (const char* other : {"Error verifying bytecode", "> Task :app:lintVitalAnalyzeRelease", "BUILD FAILED in 4m 2s", ""}) {
        EXPECT_EQ(gradleMemoryFailure(other), "") << other;
    }
}

// The advice names the setting (with an example line), the heap the build had and this machine's memory, which bounds
// the next one; with no room left it names the workers instead
TEST(AndroidTemplateGradle, MemoryAdviceNamesTheSettingAndTheMachine) {
    const std::string setting = "Project Settings > Native Plugins > Android > Gradle Properties (android.gradle_properties)";
    const std::string heap = gradleMemoryAdvice("heap", "-Xmx1536m", 16384);
    EXPECT_NE(heap.find(setting), std::string::npos) << heap;
    EXPECT_NE(heap.find("with org.gradle.jvmargs=-Xmx1536m"), std::string::npos) << heap;
    EXPECT_NE(heap.find("e.g. org.gradle.jvmargs=-Xmx4096m"), std::string::npos) << heap;
    EXPECT_NE(heap.find("16384 MiB"), std::string::npos) << heap;
    EXPECT_NE(gradleMemoryAdvice("heap", "-Xmx4g -Dfile.encoding=UTF-8", 65536).find("org.gradle.jvmargs=-Xmx8192m"), std::string::npos);
    const std::string full = gradleMemoryAdvice("heap", "-Xmx6144m", 12288);
    EXPECT_NE(full.find("org.gradle.workers.max=2"), std::string::npos) << "half of 12 GiB is no larger heap than 6 GiB: " << full;
    EXPECT_EQ(full.find("e.g. org.gradle.jvmargs"), std::string::npos) << full;
    EXPECT_NE(gradleMemoryAdvice("heap", "", 0).find("org.gradle.jvmargs=-Xmx4096m"), std::string::npos);
    EXPECT_NE(gradleMemoryAdvice("metaspace", "-Xmx2048m", 8192).find("org.gradle.jvmargs=-Xmx2048m -XX:MaxMetaspaceSize=1g"), std::string::npos);
    EXPECT_NE(gradleMemoryAdvice("kotlin", "", 8192).find("kotlin.daemon.jvmargs=-Xmx2048m"), std::string::npos);
    const std::string killed = gradleMemoryAdvice("killed", "-Xmx6144m", 8192);
    EXPECT_NE(killed.find("8192 MiB"), std::string::npos) << killed;
    EXPECT_NE(killed.find("org.gradle.workers.max=2"), std::string::npos) << killed;
    EXPECT_NE(killed.find(setting), std::string::npos) << killed;
}

#ifndef _WIN32
// A Gradle build that ran out of heap leads its error with the advice, naming the heap really in effect: the one this
// machine's memory gave the build (gradleMemoryFor, written into gradle.properties before Gradle starts), or the
// project's own line, which wins (red before: the error was Gradle's last lines, the heap and its setting unnamed;
// and the template's 1536 MiB, whatever the machine)
TEST(AndroidTemplateGradle, AHeapFailureSaysWhatToChange) {
    const int memoryMiB = HostServices::systemMemoryMiB();
    for (const bool projectLine : {false, true}) {
        TestTempDir dir("android-gradle-heap");
        GradleBuild build;
        build.workDir = dir / "work";
        build.tools.jdk = dir / "jdk";
        build.tools.gradleUserHome = dir / "gradle-home";
        if (projectLine) build.inputs.settings.gradleProperties = {"org.gradle.jvmargs=-Xmx1536m"};
        const fs::path properties = build.workDir / "gradle" / "workspaces" / "androidstudio" / "gradle.properties";
        TestTempDir::write(properties, "android.useAndroidX=true\norg.gradle.jvmargs=-Xmx1536m\n");
        // a stand-in for the wrapper's JVM: the port's lines, then a failure (JASPER_GRADLE_PROPERTIES_COPY: where it
        // copies the first gradle.properties it was given, this machine's, for a real Gradle run to use)
        TestTempDir::write(build.tools.jdk / "bin" / "java",
                           "#!/bin/sh\nC=\"$JASPER_GRADLE_PROPERTIES_COPY\"; [ -n \"$C\" ] && [ ! -e \"$C\" ] && cp gradle.properties \"$C\"\n"
                           "echo '> Task :app:lintVitalAnalyzeRelease'\necho 'Error verifying bytecode'\n"
                           "echo 'java.lang.OutOfMemoryError: Java heap space'\necho 'BUILD FAILED in 6m 31s'\nexit 1\n");
        fs::permissions(build.tools.jdk / "bin" / "java", fs::perms::owner_all);
        CommandRunner runner;
        std::string error;
        ASSERT_FALSE(runGradle(build, runner, {}, error));
        const std::string written = TestTempDir::read(properties);
        const size_t at = written.find("org.gradle.jvmargs=");
        ASSERT_NE(at, std::string::npos) << written;
        const std::string inEffect = written.substr(at, written.find('\n', at) - at);
        if (projectLine) {
            EXPECT_EQ(inEffect, "org.gradle.jvmargs=-Xmx1536m") << "the project's line wins: " << written;
            EXPECT_EQ(written.find("kotlin.daemon.jvmargs"), std::string::npos) << "nothing derived from a heap not ours: " << written;
            EXPECT_EQ(written.find("org.gradle.workers.max"), std::string::npos) << written;
        } else {
            EXPECT_NE(inEffect.find(" -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8"), std::string::npos) << written;
            EXPECT_EQ(written.find("-Xmx1536m"), std::string::npos) << "this machine's heap, not the template's: " << written;
            EXPECT_NE(written.find("kotlin.daemon.jvmargs=-Xmx"), std::string::npos) << written;
            EXPECT_EQ(written.find("org.gradle.workers.max=") != std::string::npos, memoryMiB > 0) << written;
            EXPECT_NE(written.find("android.useAndroidX=true"), std::string::npos) << "the other lines stay: " << written;
        }
        EXPECT_NE(error.find("ran out of heap memory with " + inEffect + ":"), std::string::npos) << error;
        // The next whole GiB above the project's 1536 MiB (or our minimum 2 GiB) must fit in half of RAM.
        const bool noRoom = memoryMiB > 0 && memoryMiB < (projectLine ? 4096 : 6144);
        const std::string example = noRoom ? "org.gradle.workers.max=2" : "org.gradle.jvmargs=-Xmx";
        EXPECT_NE(error.find("(android.gradle_properties), e.g. " + example), std::string::npos) << error;
        EXPECT_LT(error.find("android.gradle_properties"), error.find('\n')) << "the first line: " << error;
    }
}
#endif

// The editor's own Gradle runs size the heap and workers to the machine: a quarter of the memory within 2 and 8 GiB,
// the Kotlin daemon at most 2 GiB, about a worker per GiB of heap (one measurement: a port's 6 workers peaked at
// 5,349 MiB) within 2 and the cores; unreadable memory gets the exported project's constant line and no cap
TEST(AndroidTemplateGradle, MemoryFollowsTheMachine) {
    struct Row { int gib; int heap; int kotlin; unsigned workers[4]; };
    const Row rows[] = {{4, 2048, 1024, {2, 2, 2, 2}}, {8, 2048, 1024, {2, 2, 2, 2}}, {16, 4096, 2048, {2, 4, 4, 4}},
                        {32, 8192, 2048, {2, 4, 8, 8}}, {64, 8192, 2048, {2, 4, 8, 8}}};
    const unsigned cores[] = {2, 4, 8, 16};
    for (const Row& row : rows) {
        for (size_t i = 0; i < 4; i++) {
            const GradleMemory memory = gradleMemoryFor(row.gib * 1024, cores[i]);
            const std::string where = std::to_string(row.gib) + " GiB, " + std::to_string(cores[i]) + " cores";
            EXPECT_EQ(memory.jvmArgs, "-Xmx" + std::to_string(row.heap) + "m -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8") << where;
            EXPECT_EQ(memory.kotlinJvmArgs, "-Xmx" + std::to_string(row.kotlin) + "m") << where;
            EXPECT_EQ(memory.workersMax, row.workers[i]) << where;
        }
    }
    const GradleMemory unknown = gradleMemoryFor(0, 8);
    EXPECT_EQ(unknown.jvmArgs, "-Xmx4g -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8");
    EXPECT_EQ(unknown.workersMax, 0u) << "no workers cap";
    EXPECT_EQ(gradleMemoryLines(unknown, {}), (std::vector<std::string>{"org.gradle.jvmargs=-Xmx4g -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8",
                                                                         "kotlin.daemon.jvmargs=-Xmx2048m"}));
}

// A project's own line wins, key by key; with its own heap, nothing is derived from ours
TEST(AndroidTemplateGradle, MemoryLinesLeaveTheProjectsKeys) {
    const GradleMemory memory = gradleMemoryFor(16 * 1024, 8);
    const std::string heap = "org.gradle.jvmargs=-Xmx4096m -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8";
    EXPECT_EQ(gradleMemoryLines(memory, {}), (std::vector<std::string>{heap, "kotlin.daemon.jvmargs=-Xmx2048m", "org.gradle.workers.max=4"}));
    EXPECT_EQ(gradleMemoryLines(memory, {"org.gradle.jvmargs=-Xmx6144m"}), std::vector<std::string>{});
    EXPECT_EQ(gradleMemoryLines(memory, {" org.gradle.workers.max = 6"}), (std::vector<std::string>{heap, "kotlin.daemon.jvmargs=-Xmx2048m"}));
    EXPECT_EQ(gradleMemoryLines(memory, {"kotlin.daemon.jvmargs=-Xmx3g", "android.enableJetifier=true"}),
              (std::vector<std::string>{heap, "org.gradle.workers.max=4"}));
}

// The memory is written after the fingerprint: two machines' lines in the written project leave a template's
// fingerprint as it was (a template does not depend on the machine that built it)
TEST(AndroidTemplateGradle, MemoryIsNoFingerprintInput) {
    TestTempDir dir("android-gradle-memory-fingerprint");
    GradleBuild build;
    build.inputs = sdkInputs(dir / "project");
    build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
    build.workDir = dir / "work";
    build.tools.sdk = dir / "sdk";
    std::string error;
    ASSERT_TRUE(writeGradleProject(build, error)) << error;
    // A host default in the dependency document would contaminate both hashes on the same machine.
    nlohmann::json deps;
    ASSERT_TRUE(depsDocument(build.inputs, deps, error)) << error;
    EXPECT_EQ(deps.at("android").at("gradle_properties"), nlohmann::json::array({"android.enableJetifier=true"}));
    const std::string before = fingerprintOf(deps);
    const fs::path properties = build.workDir / "gradle" / "workspaces" / "androidstudio" / "gradle.properties";
    const std::string written = TestTempDir::read(properties);
    EXPECT_NE(written.find("org.gradle.jvmargs=-Xmx4g -XX:MaxMetaspaceSize=1g"), std::string::npos) << "the exported project's constant: " << written;
    std::vector<std::string> machines;
    for (const int gib : {8, 64}) {
        const std::vector<std::string> lines = gradleMemoryLines(gradleMemoryFor(gib * 1024, 8), build.inputs.settings.gradleProperties);
        std::string text = written;
        for (const std::string& line : lines) text += line + "\n";
        TestTempDir::write(properties, text);
        machines.push_back(text);
        EXPECT_EQ(fingerprint(build.inputs), before) << gib << " GiB";
    }
    EXPECT_NE(machines[0], machines[1]) << "the two machines' builds do get different memory";
}


TEST(AndroidTemplateGradle, WritesTheExportTemplateWithTheFourDifferences) {
    TestTempDir dir("android-gradle");
    const fs::path project = dir / "project";
    TestTempDir::write(project / "plugins/native/android/com/example/Ads.kt", "package com.example\nobject Ads { fun show() = 1 }\n");
    TestTempDir::write(project / "plugins/native/android/google-services.json", "{\"project_info\":{}}");
    GradleBuild build;
    build.inputs = sdkInputs(project);
    build.inputs.settings.minSdk = 24;
    build.inputs.configFiles = {{"google-services.json", "android"}};
    build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
    build.workDir = dir / "work";
    build.libsDir = dir / "libs";
    build.tools.sdk = dir / "sdk";
    std::string error;
    ASSERT_TRUE(writeGradleProject(build, error)) << error;
    const fs::path workspace = build.workDir / "gradle" / "workspaces" / "androidstudio";
    const std::string app = TestTempDir::read(workspace / "app" / "build.gradle");
    EXPECT_EQ(app.find("path jasperengineRootAbs+\"/CMakeLists.txt\""), std::string::npos) << "no native build: the libraries are jniLibs";
    EXPECT_EQ(app.rfind("import com.android.build.api.artifact.SingleArtifact\n", 0), 0u) << "the template script's imports first";
    EXPECT_NE(app.find("tasks.register(\"jasperTemplate\""), std::string::npos) << "the template script in the app module";
    EXPECT_NE(app.find("applicationId \"com.example.game\""), std::string::npos);
    EXPECT_NE(app.find("minSdkVersion 24"), std::string::npos);
    EXPECT_NE(app.find("versionCode 1\n"), std::string::npos) << "the version is the repack's";
    EXPECT_NE(app.find("implementation project(':nativeplugins')"), std::string::npos);
    EXPECT_NE(app.find("apply plugin: 'com.google.gms.google-services'"), std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(workspace / "app" / "google-services.json")) << "the plugin's config file beside the app module";
    EXPECT_NE(TestTempDir::read(workspace / "build.gradle").find("id 'com.google.gms.google-services' version '4.4.2' apply false"), std::string::npos);
    EXPECT_FALSE(fs::exists(workspace / "gradle" / "gradle-daemon-jvm.properties")) << "the pinned JDK, never a provisioned one";
    // the manifest: the per-build values as sentinels, the template-rebuild ones written in, in AGP's form
    const std::string manifest = TestTempDir::read(workspace / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_NE(manifest.find("android:label=\"JE_SENTINEL_LABEL\""), std::string::npos);
    EXPECT_NE(manifest.find("android:theme=\"@style/JasperSentinelTheme\""), std::string::npos);
    EXPECT_NE(manifest.find("JE_SENTINEL_FULLSCREEN"), std::string::npos);
    EXPECT_NE(manifest.find("JE_SENTINEL_KEEP_SCREEN_ON"), std::string::npos);
    EXPECT_NE(manifest.find("<uses-permission android:name=\"android.permission.VIBRATE\" />"), std::string::npos);
    EXPECT_NE(manifest.find("tools:replace=\"android:value\""), std::string::npos);
    EXPECT_NE(manifest.find("xmlns:tools="), std::string::npos);
    EXPECT_NE(manifest.find("<meta-data android:name=\"jasperengine.endProcessOnQuit\" android:value=\"true\" />"), std::string::npos)
        << "End Process On Quit written in (a template input)";
    for (const char* marker : {"{{PERMISSIONS}}", "{{LABEL}}", "{{THEME}}", "{{ICON}}", "{{ORIENTATION}}", "{{FULLSCREEN}}", "{{KEEP_SCREEN_ON}}",
                               "{{END_PROCESS_ON_QUIT}}", "{{NATIVE_APPLICATION_XML}}", "{{DEBUGGABLE}}"})
        EXPECT_EQ(manifest.find(marker), std::string::npos) << marker;
    EXPECT_EQ(manifest.find("package="), std::string::npos);
    EXPECT_EQ(manifest.find("<uses-sdk"), std::string::npos);
    EXPECT_EQ(manifest.find("screenOrientation"), std::string::npos) << "the repack writes it";
    // the placeholder icons of every name a build may set, and the asset pack's placeholder
    for (const std::string& name : iconResourceNames())
        EXPECT_TRUE(fs::is_regular_file(workspace / "app" / "jasper-template-res" / "mipmap-xxhdpi" / (name + ".png"))) << name;
    EXPECT_TRUE(fs::is_regular_file(workspace / "game_content" / "src" / "main" / "assets" / "jasper-template-placeholder.txt"));
    EXPECT_NE(TestTempDir::read(workspace / "local.properties").find("sdk.dir="), std::string::npos);
}

// player.allow_insecure_http reaches the template as the source export's Gradle project declares it: the manifest names a
// network security config allowing plain http:// to localhost always, to other hosts only when the setting is on (red
// before: none, so a target API 28+ game could send no plain http://, localhost included)
TEST(AndroidTemplateGradle, DeclaresTheExportsCleartextPolicy) {
    TestTempDir dir("android-gradle-cleartext");
    TestTempDir::write(dir / "project" / "project.yaml", "name: NetGame\nassetsDir: assets\nluaDir: lua\n");
    TestTempDir::write(dir / "project" / "assets" / "readme.txt", "assets");
    Project project;
    project.setSkipProjectLock(true);
    ASSERT_TRUE(project.loadProject(dir / "project", false));
    for (const bool insecure : {false, true}) {
        project.getApplicationSettings().allowInsecureHttp = insecure;
        GradleBuild build;
        std::string error;
        // its result also needs the editor's Android player sources beside the binary, which a test has not: the
        // inputs writeGradleProject reads are filled before them
        (void)projectInputs(project, project, false, ToolVersions(), build.inputs, error);
        build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
        build.workDir = dir / (insecure ? "work-insecure" : "work");
        build.tools.sdk = dir / "sdk";
        ASSERT_TRUE(writeGradleProject(build, error)) << error;
        const fs::path app = build.workDir / "gradle" / "workspaces" / "androidstudio" / "app";
        const std::string manifest = TestTempDir::read(app / "src" / "main" / "AndroidManifest.xml");
        const size_t application = manifest.find("<application");
        const size_t at = manifest.find("android:networkSecurityConfig=\"@xml/game_network_security_config\"");
        ASSERT_NE(at, std::string::npos) << manifest;
        EXPECT_GT(at, application);
        EXPECT_LT(at, manifest.find('>', application)) << "an attribute of <application>: " << manifest;
        const fs::path config = app / "jasper-template-res" / "xml" / "game_network_security_config.xml";
        ASSERT_TRUE(fs::is_regular_file(config)) << config;
        const std::string xml = TestTempDir::read(config);
        EXPECT_NE(xml.find(std::string("<base-config cleartextTrafficPermitted=\"") + (insecure ? "true" : "false") + "\"/>"),
                  std::string::npos) << xml;
        EXPECT_NE(xml.find("<domain includeSubdomains=\"false\">localhost</domain>"), std::string::npos) << xml;
    }
}

TEST(AndroidTemplateGradle, AFullBuildWritesTheBuildsValues) {
    TestTempDir dir("android-gradle");
    GradleBuild build;
    build.inputs = sdkInputs(dir / "project");
    build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
    build.workDir = dir / "work";
    build.tools.sdk = dir / "sdk";
    build.full = true;
    build.format = "aab";
    build.contentDir = dir / "content";
    TestTempDir::write(build.contentDir / "game.json", "{}");
    build.label = "My Game";
    build.versionCode = 7;
    build.versionName = "7.0";
    std::string error;
    ASSERT_TRUE(writeGradleProject(build, error)) << error;
    const fs::path workspace = build.workDir / "gradle" / "workspaces" / "androidstudio";
    const std::string manifest = TestTempDir::read(workspace / "app" / "src" / "main" / "AndroidManifest.xml");
    EXPECT_EQ(manifest.find("JE_SENTINEL"), std::string::npos);
    EXPECT_NE(manifest.find("android:label=\"My Game\""), std::string::npos);
    EXPECT_NE(TestTempDir::read(workspace / "app" / "build.gradle").find("versionCode 7\n"), std::string::npos);
    EXPECT_TRUE(fs::is_regular_file(workspace / "game_content" / "src" / "main" / "assets" / "game.json"));
}

// the level reaches Gradle in the template and the full build alike: ndk.debugSymbolLevel of the release build type
TEST(AndroidTemplateGradle, WritesTheDebugSymbolsLevel) {
    for (const auto& [level, line] : std::vector<std::pair<std::string, std::string>>{
             {"full", "debugSymbolLevel = 'FULL'"}, {"symbol_table", "debugSymbolLevel = 'SYMBOL_TABLE'"}, {"none", "debugSymbolLevel = 'NONE'"}}) {
        for (const bool full : {false, true}) {
            SCOPED_TRACE(level + (full ? " (full build)" : " (template)"));
            TestTempDir dir("android-gradle-symbols");
            GradleBuild build;
            build.inputs = sdkInputs(dir / "project");
            build.inputs.settings.debugSymbols = level;
            build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
            build.workDir = dir / "work";
            build.tools.sdk = dir / "sdk";
            build.full = full;
            if (full) {
                build.format = "aab";
                build.contentDir = dir / "content";
                TestTempDir::write(build.contentDir / "game.json", "{}");
            }
            std::string error;
            ASSERT_TRUE(writeGradleProject(build, error)) << error;
            const std::string app = TestTempDir::read(build.workDir / "gradle" / "workspaces" / "androidstudio" / "app" / "build.gradle");
            EXPECT_NE(app.find("                " + line + "\n"), std::string::npos) << app;
            if (level != "full") {
                EXPECT_EQ(app.find("debugSymbolLevel = 'FULL'"), std::string::npos);
            }
        }
    }
}

TEST(AndroidTemplateGradle, ABadGradlePluginEntryIsRefused) {
    TestTempDir dir("android-gradle");
    GradleBuild build;
    build.inputs = sdkInputs(dir / "project");
    build.inputs.settings.gradlePlugins = {"google services 4.4"};
    build.engineDir = fs::path(JASPER_TEST_REPO_DIR) / "engine";
    build.workDir = dir / "work";
    std::string error;
    EXPECT_FALSE(writeGradleProject(build, error));
    EXPECT_NE(error.find("plugin.id:version"), std::string::npos) << error;
}

}
