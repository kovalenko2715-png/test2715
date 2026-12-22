// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// An APK or Android App Bundle from a prebuilt player (docs/specs/S30-shipping.md R13), with the
// SDK's tools and no NDK, CMake or Gradle: the manifest from the project's Android settings, its
// icons (every density, round and adaptive: AndroidIcons) compiled with aapt2, an aapt2 link of the
// player's compiled resources (stable ids) and the game's content as assets/game, the player's dex
// and the selected ABIs' libraries (stored, or compressed in an APK for minSdk < 23 as Gradle
// packages them), zipalign -P 16, apksigner (or bundletool and jarsigner for a bundle, whose
// content is the install-time asset pack game_content: docs/specs/S98-editor-tooling-gaps.md
// REQ-16). Every content file is then looked up in the package (REQ-13). A missing tool fails the
// build with what installs it; nothing falls back to Gradle.

#include "Project.h"
#include "ShippingTypes.h"
#include "util/CommandRunner.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor::platform {

    struct AndroidPackage {
        AndroidProjectSettings settings;
        // Player > Resolution and Presentation: the manifest's screenOrientation and keep-screen-on
        PresentationSettings presentation;
        std::string label;
        std::string applicationId;
        unsigned int versionCode = 1;
        std::string versionName = "1.0";
        bool astc = true;                      // supports-gl-texture ASTC (no ETC2 fallback)
        // the <uses-permission> names (Exporter::androidManifestPermissions: the ticked ones and what the
        // game's code and settings need); android.extra_permissions (settings) are declared beside them
        std::vector<std::string> permissions;
        // Project Settings > Player > Allow Insecure HTTP: the package's network security config
        // (Exporter::androidNetworkSecurityConfig) allows plain http:// to every host, not only localhost
        bool allowInsecureHttp = false;
        std::filesystem::path runtimeDir;      // the player runtime's android/
        std::filesystem::path contentDir;      // the game's content (assets/game of the package)
        std::filesystem::path projectPath;     // the project's icons are relative to it
        std::filesystem::path workDir;
        std::filesystem::path output;
        // Aab, or an APK (Apk and ApkPerAbi alike: the caller makes one package per ABI, with abis)
        AndroidFormat format = AndroidFormat::Aab;
        // the ABIs it holds; empty: the project's selection (settings)
        std::vector<std::string> abis;
        bool debug = false;
        // empty: the debug keystore (made with keytool when missing)
        std::filesystem::path keystore;
        std::string keystoreAlias;
        std::string keystorePassword;          // else JASPER_ANDROID_KS_PASS
        std::string keyPassword;               // else JASPER_ANDROID_KEY_PASS, else the keystore's
        // a bundle's bundletool jar; empty: the pinned one, downloaded once (AndroidTools::bundletoolJar)
        std::filesystem::path bundletool;
        // where the content goes below assets/: the prebuilt player reads assets/game; an Android
        // Compile build's library reads the assets root, as the Gradle-built game does ("")
        std::string contentFolder = "game";
        // per ABI, the native libraries packaged instead of the runtime's lib/<abi>/ (an Android
        // Compile build's, docs/specs/S103-android-compile-in-editor.md R6); an ABI not listed
        // takes the runtime's
        std::map<std::string, std::vector<std::filesystem::path>> nativeLibraries;
        // a bundle's BUNDLE-METADATA files: path below BUNDLE-METADATA/ -> the file (native debug
        // metadata, S103 R5)
        std::map<std::string, std::filesystem::path> bundleMetadata;
    };

    // Android's asset filter (androidResources.ignoreAssetsPattern of the Gradle template): its
    // default without "<dir>_*", which drops every folder starting with "_"; hidden and version
    // control files stay out. A prebuilt package leaves out the same names.
    extern const char* const kAndroidIgnoreAssetsPattern;
    // whether the pattern leaves out a file or folder of that name
    bool isIgnoredAndroidAsset(const std::string& name);

    // the App Bundle's install-time asset pack holding the game's content
    extern const char* const kAndroidContentPack;

    // What keytool's output says is wrong with a keystore and its key, in words a user can act on
    // (the wrong store or key password, no such alias, not a keystore); "" when it says none of it
    std::string describeKeystoreFailure(const std::string& keytoolOutput, const std::filesystem::path& keystore, const std::string& alias);

    // whether a package compresses its native libraries (an APK for minSdk < 23, as the Android
    // Gradle plugin does; its manifest then says extractNativeLibs="true") or stores them
    bool compressesNativeLibraries(const AndroidPackage& package);

    // whether a player runtime's android/AndroidManifest.template.xml has the {{DEBUGGABLE}} marker
    // (docs/specs/build-and-run-on-device.md R9): an older runtime builds as before, and Patch And
    // Run cannot reach its packages
    bool androidRuntimeHasDebuggableMarker(const std::filesystem::path& runtimeAndroidDir);

    // The <application> attributes that keep data://bundles/ (files/bundles: content the game can
    // download again) out of Android's Auto Backup, whose 25 MB quota a large file would exceed
    // (the whole backup is then skipped): the rules of API 23 to 30 and those of 31 and later, each
    // when the SDK the manifest is linked against (the target SDK) has its attribute. The rule files
    // are resources of the player (engine/workspaces/androidstudio/app/src/main/res/xml). "" when
    // the app is not backed up at all. A template's {{BACKUP_RULES}} marker takes them
    std::string androidBackupRulesAttributes(bool allowBackup, unsigned int targetSdk);

    // the network security config a package compiles into its own resources (a runtime's template names none)
    extern const char* const kAndroidNetworkSecurityConfig;

    // the AndroidManifest.xml of a package (the runtime's template with the settings filled in;
    // {{DEBUGGABLE}}, when the template has it, says android:debuggable="true" for a debug package;
    // <application> names the package's network security config, kAndroidNetworkSecurityConfig)
    bool writeAndroidManifest(const AndroidPackage& package, const std::string& templateText, std::string& manifest, std::string& error);

    bool buildAndroidPackage(const AndroidPackage& package, CommandRunner& runner, const std::function<bool()>& cancelled,
                             std::vector<BuildWarning>& warnings, std::string& error);

    // An APK or bundle from a project's Android template (docs/specs/S103-android-compile-in-editor.md R11; the template
    // is AndroidSdkTemplate's), without Gradle: the build's native libraries (nativeLibraries, every packaged ABI) in the
    // template's slots, the per-build values written where its sentinels are, an aapt2 link of its compiled resources and
    // the build's icons with its stable ids, its dex unchanged and in order, its Java resources, SDK libraries and assets
    // with the content beside them (contentFolder); zipalign and apksigner, or bundletool (its config and metadata, and
    // bundleMetadata) and jarsigner. runtimeDir is not read; applicationId must be the template's.
    bool buildAndroidPackageFromTemplate(const AndroidPackage& package, const std::filesystem::path& templateDir, CommandRunner& runner,
                                         const std::function<bool()>& cancelled, std::vector<BuildWarning>& warnings, std::string& error);

    // Signs a package another tool made (S103 AC7's full Gradle build, unsigned) as the editor signs its own: an APK
    // aligned (zipalign -P 16) and signed with apksigner, a bundle with jarsigner, with the package's key (the
    // project's keystore, or the debug one), into package.output
    bool signAndroidPackage(const AndroidPackage& package, const std::filesystem::path& unsignedPackage, CommandRunner& runner,
                            std::vector<BuildWarning>& warnings, std::string& error);

    // A template's merged manifest with the build's repack-applied values (S103 R10) written where its sentinels are:
    // the label, the theme and fullscreen, keep-screen-on, and the orientation; the settings moved into its
    // fingerprint (template.json "moved") are already written in. False with error when a sentinel is not there.
    bool writeTemplateManifest(const AndroidPackage& package, const std::string& mergedManifest, const std::vector<std::string>& expected,
                               std::string& manifest, std::string& error);

    // content-bundles R61: the SHA-256 of the certificate of the key the package is signed with (the
    // project's keystore, its passwords checked as signing checks them), what a protected build binds
    // its content key to. `bound` false, and no digest, for the debug keystore: a debug-signed build
    // is not bound (W-ANDROID-DEBUG-KEY says it is not for release)
    bool androidSigningCertificate(const AndroidPackage& package, CommandRunner& runner, std::vector<BuildWarning>& warnings,
                                   std::array<uint8_t, 32>& digest, bool& bound, std::string& error);

    // the project's selected ABIs (Project Settings > Android > Architectures), in package order
    std::vector<std::string> selectedAndroidAbis(const AndroidProjectSettings& settings);

    // the lowest target API level Google Play takes for new apps and updates (since 31 August 2026,
    // developer.android.com/google/play/requirements/target-sdk)
    constexpr unsigned int kGooglePlayMinTargetSdk = 36;
    // what Google Play refuses in a release build of these settings, each with the setting to change:
    // a target API level below kGooglePlayMinTargetSdk (W-ANDROID-TARGET-SDK), a 32-bit ABI without
    // its 64-bit pair (W-ANDROID-64-BIT). Both build routes warn, Play does the refusing
    std::vector<BuildWarning> googlePlayWarnings(const AndroidProjectSettings& settings);
    // The documented limits of a native debug symbols upload, in bytes: 800 MB (Play Console Help,
    // support.google.com/googleplay/android-developer/answer/9848633) and 1.6 GB
    // (developer.android.com/build/include-native-symbols). Neither source says compressed or uncompressed, so the
    // build warns past either reading; whether Play refuses such a bundle is not known
    constexpr uint64_t kPlaySymbolsLimitCompressed = 800'000'000;
    constexpr uint64_t kPlaySymbolsLimitUncompressed = 1'600'000'000;
    // W-ANDROID-SYMBOLS-SIZE for an App Bundle whose native debug symbols (BUNDLE-METADATA/
    // com.android.tools.build.debugsymbols/) are over kPlaySymbolsLimitCompressed compressed in the bundle or over
    // kPlaySymbolsLimitUncompressed uncompressed; none when within both. A warning: the build goes on
    std::vector<BuildWarning> bundleSymbolsSizeWarnings(uint64_t compressed, uint64_t uncompressed);
    // those of each App Bundle (.aab) a build made (an APK carries no debug symbols)
    std::vector<BuildWarning> bundleSymbolsSizeWarnings(const std::vector<std::filesystem::path>& packages);
    // the bytes of each ABI's native libraries in a player runtime's android/ (lib/<abi>/*.so):
    // what an APK of that ABI carries, stored (Build Settings shows the package sizes from it)
    std::vector<std::pair<std::string, uint64_t>> androidLibrarySizes(const std::filesystem::path& runtimeAndroidDir,
                                                                      const std::vector<std::string>& abis);

}
