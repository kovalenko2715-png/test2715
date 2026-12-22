// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AndroidPackager.h"
#include "util/NativePlugins.h"

#include "AndroidIcons.h"
#include "AndroidSdkTemplate.h"
#include "Exporter.h"
#include "Out.h"
#include "util/PlatformRules.h"
#include "io/AtomicFile.h"
#include "platform/AndroidTools.h"
#include "util/FileUtils.h"
#include "util/Sha256.h"
#include "util/ZipArchive.h"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <utility>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::platform {

namespace fs = std::filesystem;

namespace {

    bool readText(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return true;
    }

    void replaceAll(std::string& text, const std::string& marker, const std::string& value) {
        for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + value.size())) text.replace(at, marker.size(), value);
    }

    // a tool run; its output in the build log, a failure with its last lines
    bool run(CommandRunner& runner, const std::vector<std::string>& args, const fs::path& dir, std::string& error) {
        std::string tail;
        int code = -1;
        runner.runArgs(args, dir, [&tail](const std::string& line) {
            Out::build("%s", line.c_str());
            tail += line + "\n";
            if (tail.size() > 4000) tail.erase(0, tail.size() - 4000);
        }, &code);
        if (code != 0) {
            error = fs::path(args.front()).filename().string() + " failed (exit " + std::to_string(code) + ")" + (tail.empty() ? "" : ":\n" + tail);
            return false;
        }
        return true;
    }

    // a secret for a tool, through a file only this user reads (never on a command line)
    struct SecretFile {
        fs::path path;
        ~SecretFile() {
            std::error_code ec;
            if (!path.empty()) fs::remove(path, ec);
        }
        bool write(const fs::path& dir, const std::string& name, const std::string& value) {
            path = dir / name;
            std::error_code ec;
            fs::remove(path, ec);
            {
                std::ofstream out(path, std::ios::binary);
                if (!out) return false;
            }
            fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
            std::ofstream out(path, std::ios::binary | std::ios::trunc);
            out << value;
            return static_cast<bool>(out);
        }
    };

    // The key a package is signed with, its passwords in owner-only files for as long as it lives
    struct SigningKey {
        fs::path keystore;
        std::string alias;
        SecretFile storeSecret, keySecret;
    };

    // The project's keystore, or the debug one (made when missing), checked before any packaging: a
    // wrong password or alias fails here with what to change. The passwords go through files, on
    // no command line and in no log.
    bool prepareSigningKey(const AndroidPackage& package, const AndroidToolchain& tools, CommandRunner& runner,
                           std::vector<BuildWarning>& warnings, SigningKey& key, std::string& error) {
        std::error_code ec;
        key.keystore = package.keystore;
        key.alias = package.keystoreAlias;
        std::string storePassword = package.keystorePassword;
        std::string keyPassword = package.keyPassword;
        if (key.keystore.empty()) {
            const char* home = std::getenv("HOME");
#ifdef _WIN32
            if (!home) home = std::getenv("USERPROFILE");
#endif
            key.keystore = fs::path(home ? home : ".") / ".android" / "debug.keystore";
            key.alias = "androiddebugkey";
            storePassword = "android";
            keyPassword = "android";
            if (!package.debug)
                warnings.push_back({"W-ANDROID-DEBUG-KEY", "signed with the debug keystore (" + key.keystore.string() +
                                                               "): set Project Settings > Android > Keystore for a release the stores accept"});
            if (!fs::exists(key.keystore, ec)) {
                fs::create_directories(key.keystore.parent_path(), ec);
                if (!run(runner, {tools.keytool.path.string(), "-J-Duser.language=en", "-genkeypair", "-v", "-keystore", key.keystore.string(),
                                  "-storepass", "android", "-alias", "androiddebugkey", "-keypass", "android", "-keyalg", "RSA", "-keysize",
                                  "2048", "-validity", "10000", "-dname", "CN=Android Debug,O=Android,C=US"},
                         package.workDir, error))
                    return false;
            }
        } else {
            if (!fs::is_regular_file(key.keystore, ec)) {
                error = "the keystore " + key.keystore.string() + " does not exist (Project Settings > Android > Keystore)";
                return false;
            }
            if (storePassword.empty()) {
                const char* env = std::getenv("JASPER_ANDROID_KS_PASS");
                if (env) storePassword = env;
            }
            if (keyPassword.empty()) {
                const char* env = std::getenv("JASPER_ANDROID_KEY_PASS");
                keyPassword = env ? env : storePassword;
            }
            if (storePassword.empty()) {
                error = "the keystore " + key.keystore.string() + " needs its password: enter it in Build Settings, or set JASPER_ANDROID_KS_PASS "
                        "(it is never saved)";
                return false;
            }
            if (key.alias.empty()) {
                error = "the keystore " + key.keystore.string() + " has no alias set (Project Settings > Android > Keystore)";
                return false;
            }
        }
        if (!key.storeSecret.write(package.workDir, ".ks-pass", storePassword) || !key.keySecret.write(package.workDir, ".key-pass", keyPassword)) {
            error = "cannot pass the keystore passwords to the signing tool";
            return false;
        }
        // a certificate request reads the private key, so it needs the store and the key password;
        // it changes nothing, and its output stays out of the build log
        std::string output;
        int code = -1;
        const fs::path request = package.workDir / ".key-check.csr";
        runner.runArgs({tools.keytool.path.string(), "-J-Duser.language=en", "-certreq", "-keystore", key.keystore.string(), "-alias", key.alias,
                        "-storepass:file", key.storeSecret.path.string(), "-keypass:file", key.keySecret.path.string(), "-file", request.string()},
                       package.workDir, [&output](const std::string& line) { output += line + "\n"; }, &code);
        fs::remove(request, ec);
        if (code != 0) {
            error = describeKeystoreFailure(output, key.keystore, key.alias);
            if (error.empty()) error = "keytool cannot read the key " + key.alias + " of " + key.keystore.string() + " (exit " + std::to_string(code) + "):\n" + output;
            return false;
        }
        return true;
    }

    bool copyTree(const fs::path& from, const fs::path& to, std::string& error) {
        std::error_code ec;
        fs::create_directories(to, ec);
        fs::copy(from, to, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (ec) {
            error = "cannot copy " + from.string() + ": " + ec.message();
            return false;
        }
        return true;
    }

}

bool androidSigningCertificate(const AndroidPackage& input, CommandRunner& runner, std::vector<BuildWarning>& warnings,
                               std::array<uint8_t, 32>& digest, bool& bound, std::string& error) {
    bound = false;
    if (input.keystore.empty()) return true;
    const AndroidToolchain tools = AndroidTools::discover(input.settings.targetSdk);
    if (tools.keytool.path.empty()) {
        error = "keytool is needed to read the keystore's certificate (Protect Content binds the build to it): install a JDK";
        return false;
    }
    // This runs before the export has a target directory. keytool resolves its files
    // from its working directory, and simultaneous builds must never share them.
    std::error_code ec;
    AndroidPackage package = input;
    package.keystore = fs::absolute(input.keystore, ec);
    if (ec) {
        error = "cannot resolve the Android keystore: " + ec.message();
        return false;
    }
    fs::path temp = fs::temp_directory_path(ec);
    if (!ec) temp = fs::absolute(temp, ec);
    if (ec) {
        error = "cannot locate the temporary directory for Android signing: " + ec.message();
        return false;
    }
    package.workDir = io::makeTemporarySiblingPath(temp / "jasper-android-signing");
    if (!fs::create_directory(package.workDir, ec)) {
        error = "cannot create a temporary directory for Android signing";
        return false;
    }
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ignored;
            fs::remove(dir, ignored);
        }
    } cleanup{package.workDir};
    fs::permissions(package.workDir, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (ec) {
        error = "cannot make the temporary Android signing directory private: " + ec.message();
        return false;
    }
    SigningKey key;
    if (!prepareSigningKey(package, tools, runner, warnings, key, error)) return false;
    const fs::path certificate = package.workDir / ".signing-certificate.der";
    std::string output;
    int code = -1;
    runner.runArgs({tools.keytool.path.string(), "-J-Duser.language=en", "-exportcert", "-keystore", key.keystore.string(), "-alias", key.alias,
                    "-storepass:file", key.storeSecret.path.string(), "-file", certificate.string()},
                   package.workDir, [&output](const std::string& line) { output += line + "\n"; }, &code);
    std::ifstream in(certificate, std::ios::binary);
    const std::string der = in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string();
    in.close();
    fs::remove(certificate, ec);
    if (code != 0 || der.empty()) {
        error = "keytool cannot export the certificate of key " + key.alias + " in " + key.keystore.string() + " (exit " + std::to_string(code) + "):\n" + output;
        return false;
    }
    Sha256 hash;
    hash.update(der.data(), der.size());
    digest = hash.finish();
    bound = true;
    return true;
}

const char* const kAndroidIgnoreAssetsPattern = "!.svn:!.git:!.ds_store:!*.scc:.*:!CVS:!thumbs.db:!picasa.ini:!*~";
const char* const kAndroidContentPack = "game_content";

bool isIgnoredAndroidAsset(const std::string& name) {
    std::string lower = name;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const std::string pattern = kAndroidIgnoreAssetsPattern;
    size_t start = 0;
    while (start <= pattern.size()) {
        const size_t end = std::min(pattern.find(':', start), pattern.size());
        std::string token = pattern.substr(start, end - start);
        start = end + 1;
        if (!token.empty() && token[0] == '!') token.erase(0, 1);
        std::transform(token.begin(), token.end(), token.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (token.empty()) continue;
        // a leading or trailing * (the only wildcards the pattern uses)
        if (token.front() == '*') {
            const std::string tail = token.substr(1);
            if (lower.size() >= tail.size() && lower.compare(lower.size() - tail.size(), tail.size(), tail) == 0) return true;
        } else if (token.back() == '*') {
            if (lower.compare(0, token.size() - 1, token, 0, token.size() - 1) == 0) return true;
        } else if (lower == token) {
            return true;
        }
    }
    return false;
}

std::string describeKeystoreFailure(const std::string& output, const fs::path& keystore, const std::string& alias) {
    const auto says = [&output](const char* text) { return output.find(text) != std::string::npos; };
    if (says("keystore password was incorrect") || says("password was incorrect"))
        return "the password of the keystore " + keystore.string() + " is wrong: enter the right one in Build Settings, or set JASPER_ANDROID_KS_PASS";
    if (says("Cannot recover key") || says("Get Key failed") || says("UnrecoverableKeyException"))
        return "the password of the key " + alias + " in " + keystore.string() + " is wrong: enter the right one in Build Settings, or set JASPER_ANDROID_KEY_PASS";
    if (says("does not exist") || says("has no key"))
        return "the keystore " + keystore.string() + " has no key named " + alias + " (Project Settings > Android > Key Alias)";
    if (says("keystore format") || says("Unrecognized") || says("not a keystore") || says("Illegal") || says("toDerInputStream"))
        return keystore.string() + " is not a keystore (Project Settings > Android > Keystore)";
    return "";
}

std::string androidBackupRulesAttributes(bool allowBackup, unsigned int targetSdk) {
    if (!allowBackup) return "";
    std::string attributes;
    if (targetSdk >= 23) attributes += "\n        android:fullBackupContent=\"@xml/jasperengine_backup_rules\"";
    if (targetSdk >= 31) attributes += "\n        android:dataExtractionRules=\"@xml/jasperengine_data_extraction_rules\"";
    return attributes;
}

const char* const kAndroidNetworkSecurityConfig = "game_network_security_config";

bool writeAndroidManifest(const AndroidPackage& package, const std::string& templateText, std::string& manifest, std::string& error) {
    manifest = templateText;
    for (const char* marker : {"{{VERSION_CODE}}", "{{VERSION_NAME}}", "{{MIN_SDK}}", "{{TARGET_SDK}}", "{{LABEL}}", "{{PERMISSIONS}}",
                               "{{ALLOW_BACKUP}}", "{{ICON}}", "{{THEME}}", "{{ORIENTATION}}", "{{FULLSCREEN}}", "{{KEEP_SCREEN_ON}}",
                               "{{TEXTURE_SUPPORT}}", "{{NATIVE_MANIFEST_XML}}", "{{NATIVE_APPLICATION_XML}}"}) {
        if (manifest.find(marker) == std::string::npos) {
            error = std::string("the player's AndroidManifest.template.xml has no ") + marker + " (a runtime of another version?)";
            return false;
        }
    }
    std::string permissions;
    std::set<std::string> declared;
    // Project Settings > Native Plugins > Android: the permissions by full name after the package's,
    // each once, and the raw XML (code-free: a fragment with tools: merge rules makes the build
    // compile, Exporter NativeNeeds)
    std::vector<std::string> names = package.permissions;
    names.insert(names.end(), package.settings.extraPermissions.begin(), package.settings.extraPermissions.end());
    for (const std::string& permission : names) {
        if (permission.find_first_not_of(" \t") == std::string::npos || !declared.insert(permission).second) continue;
        permissions += "    <uses-permission android:name=\"" + Exporter::escapeXml(permission) + "\" />\n";
    }
    const std::pair<const char*, const std::string*> fragments[] = {{"android.manifest_xml", &package.settings.manifestXml},
                                                                    {"android.manifest_application_xml", &package.settings.manifestApplicationXml}};
    for (const auto& [setting, xml] : fragments) {
        const std::string why = NativePlugins::xmlFragmentError(*xml);
        if (!why.empty()) {
            error = std::string("Project Settings > Native Plugins > Android (") + setting + ") is " + why;
            return false;
        }
    }
    auto fragment = [](std::string xml, const char* indent) {
        xml.erase(std::remove(xml.begin(), xml.end(), '\r'), xml.end());
        if (xml.find_first_not_of(" \t\n") == std::string::npos) return std::string();
        std::string out;
        size_t start = 0;
        while (start < xml.size()) {
            const size_t end = xml.find('\n', start);
            const std::string line = xml.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (line.find_first_not_of(" \t") != std::string::npos) out += indent + line + "\n";
            if (end == std::string::npos) break;
            start = end + 1;
        }
        return out;
    };
    const bool hasIcon = !package.settings.launcherIcon.empty() ||
                         (!package.settings.adaptiveIconForeground.empty() && !package.settings.adaptiveIconBackground.empty());
    // the default orientation, or auto-rotation within the allowed ones (the user's rotation lock kept)
    bool unsupportedRotation = false;
    const int requestedOrientation = PlatformRules::androidRequestedOrientation(package.presentation.defaultOrientation,
        package.presentation.effectiveAllowedOrientations(), &unsupportedRotation);
    if (unsupportedRotation) {
        Out::warning("Android cannot restrict auto-rotation to the allowed orientations of Player settings; "
                     "the package allows all four (fullUser)");
    }
    const std::string orientation = PlatformRules::androidManifestOrientation(requestedOrientation);
    replaceAll(manifest, "{{VERSION_CODE}}", std::to_string(package.versionCode));
    replaceAll(manifest, "{{VERSION_NAME}}", Exporter::escapeXml(package.versionName));
    replaceAll(manifest, "{{MIN_SDK}}", std::to_string(package.settings.minSdk));
    replaceAll(manifest, "{{TARGET_SDK}}", std::to_string(package.settings.targetSdk));
    replaceAll(manifest, "{{LABEL}}", Exporter::escapeXml(package.label));
    replaceAll(manifest, "{{PERMISSIONS}}", permissions);
    replaceAll(manifest, "{{ALLOW_BACKUP}}", package.settings.allowBackup ? "true" : "false");
    // (a runtime of an older editor has no marker, and no rule files)
    replaceAll(manifest, "{{BACKUP_RULES}}", androidBackupRulesAttributes(package.settings.allowBackup, package.settings.targetSdk));
    // the game's icons (writeAndroidLauncherIcons ic_launcher_game), the round one an attribute of
    // its own after the marker's (a runtime's template has no marker for it)
    replaceAll(manifest, "{{ICON}}", hasIcon ? "@mipmap/ic_launcher_game\"\n        android:roundIcon=\"@mipmap/ic_launcher_game_round" : "@mipmap/ic_launcher");
    replaceAll(manifest, "{{THEME}}", package.settings.fullscreen ? "@style/AppTheme" : "@style/AppThemeWindowed");
    replaceAll(manifest, "{{ORIENTATION}}", orientation.empty() ? "" : "\n            android:screenOrientation=\"" + orientation + "\"");
    replaceAll(manifest, "{{FULLSCREEN}}", package.settings.fullscreen ? "true" : "false");
    replaceAll(manifest, "{{KEEP_SCREEN_ON}}", package.presentation.keepScreenOn ? "true" : "false");
    // (a runtime of an older editor has no marker: MainActivity's default, on)
    replaceAll(manifest, "{{END_PROCESS_ON_QUIT}}", package.settings.endProcessOnQuit ? "true" : "false");
    replaceAll(manifest, "{{TEXTURE_SUPPORT}}", package.astc ? "    <supports-gl-texture android:name=\"GL_KHR_texture_compression_astc_ldr\" />\n" : "");
    replaceAll(manifest, "{{NATIVE_MANIFEST_XML}}", fragment(package.settings.manifestXml, "    "));
    replaceAll(manifest, "{{NATIVE_APPLICATION_XML}}", fragment(package.settings.manifestApplicationXml, "        "));
    // compressed libraries are extracted at install (the template says false: stored, loaded from
    // the APK)
    if (compressesNativeLibraries(package))
        replaceAll(manifest, "android:extractNativeLibs=\"false\"", "android:extractNativeLibs=\"true\"");
    // a Development Build's package lets `adb shell run-as` into its files (Patch And Run)
    replaceAll(manifest, "{{DEBUGGABLE}}", package.debug ? "\n        android:debuggable=\"true\"" : "");
    // a game: Android 16 (target API 36) ignores the orientation lock and resizability of other
    // apps on large screens (sw600dp), and Android 17 drops their opt-out. Written here, not in the
    // template, so a runtime of an older editor gets it too
    const size_t application = manifest.find("<application");
    if (application != std::string::npos && manifest.find("android:appCategory") == std::string::npos)
        manifest.insert(application + std::string("<application").size(), "\n        android:appCategory=\"game\"");
    // plain http:// as the Gradle project declares it (localhost always): without a config a target
    // API 28+ app may send none, localhost included. Written here, not in the template, so a runtime
    // of an older editor gets it too
    if (application != std::string::npos && manifest.find("android:networkSecurityConfig") == std::string::npos)
        manifest.insert(application + std::string("<application").size(),
                        std::string("\n        android:networkSecurityConfig=\"@xml/") + kAndroidNetworkSecurityConfig + "\"");
    return true;
}

bool androidRuntimeHasDebuggableMarker(const fs::path& runtimeAndroidDir) {
    std::string text;
    return readText(runtimeAndroidDir / "AndroidManifest.template.xml", text) && text.find("{{DEBUGGABLE}}") != std::string::npos;
}

bool compressesNativeLibraries(const AndroidPackage& package) {
    // as the Android Gradle plugin packages them: an APK for devices before Android 6 (API 23,
    // which first loads libraries from the APK) compresses them, about a third of their size in
    // the file; from minSdk 23, and in a bundle (bundletool makes each device's APK), they stay
    // stored and are never extracted
    return package.format != AndroidFormat::Aab && package.settings.minSdk < 23;
}

std::vector<std::string> selectedAndroidAbis(const AndroidProjectSettings& settings) {
    std::vector<std::string> abis;
    if (settings.abiArm64V8a) abis.push_back("arm64-v8a");
    if (settings.abiArmeabiV7a) abis.push_back("armeabi-v7a");
    if (settings.abiX86_64) abis.push_back("x86_64");
    return abis;
}

std::vector<BuildWarning> googlePlayWarnings(const AndroidProjectSettings& settings) {
    std::vector<BuildWarning> warnings;
    if (settings.targetSdk < kGooglePlayMinTargetSdk) {
        warnings.push_back({"W-ANDROID-TARGET-SDK", "targets API level " + std::to_string(settings.targetSdk) +
                                                        ": Google Play takes new apps and updates only when they target API level " +
                                                        std::to_string(kGooglePlayMinTargetSdk) +
                                                        " or later; raise Project Settings > Android > Target SDK"});
    }
    if (settings.abiArmeabiV7a && !settings.abiArm64V8a) {
        warnings.push_back({"W-ANDROID-64-BIT", "armeabi-v7a without arm64-v8a: Google Play refuses a 32-bit ABI without its 64-bit one; "
                                                "select arm64-v8a in Project Settings > Android > Architectures"});
    }
    return warnings;
}

std::vector<BuildWarning> bundleSymbolsSizeWarnings(uint64_t compressed, uint64_t uncompressed) {
    if (compressed <= kPlaySymbolsLimitCompressed && uncompressed <= kPlaySymbolsLimitUncompressed) return {};
    const auto mb = [](uint64_t bytes) {
        char text[64];
        std::snprintf(text, sizeof(text), "%.1f MB (%llu bytes)", static_cast<double>(bytes) / 1e6, static_cast<unsigned long long>(bytes));
        return std::string(text);
    };
    return {{"W-ANDROID-SYMBOLS-SIZE",
             "the App Bundle's native debug symbols are " + mb(compressed) + " compressed in the bundle and " + mb(uncompressed) +
                 " uncompressed. The documented limits for a native debug symbols file are 800 MB (Play Console Help, "
                 "support.google.com/googleplay/android-developer/answer/9848633) and 1.6 GB (developer.android.com/build/include-native-symbols); "
                 "neither says whether compressed or uncompressed. To upload less, set Project Settings > Player > Android > Debug Symbols "
                 "to Public (function names only); the build keeps the full symbols in .jasperengine/symbols either way"}};
}

std::vector<BuildWarning> bundleSymbolsSizeWarnings(const std::vector<fs::path>& packages) {
    std::vector<BuildWarning> warnings;
    for (const fs::path& package : packages) {
        if (package.extension() != ".aab") continue;
        ZipReader zip;
        std::string error;
        if (!zip.open(package, error)) continue;
        uint64_t compressed = 0, uncompressed = 0;
        for (const ZipEntryInfo& entry : zip.entries()) {
            if (entry.directory || entry.name.rfind("BUNDLE-METADATA/com.android.tools.build.debugsymbols/", 0) != 0) continue;
            compressed += entry.compressedSize;
            uncompressed += entry.size;
        }
        for (BuildWarning& warning : bundleSymbolsSizeWarnings(compressed, uncompressed)) warnings.push_back(std::move(warning));
    }
    return warnings;
}

std::vector<std::pair<std::string, uint64_t>> androidLibrarySizes(const fs::path& runtimeAndroidDir,
                                                                            const std::vector<std::string>& abis) {
    std::vector<std::pair<std::string, uint64_t>> sizes;
    std::error_code ec;
    for (const std::string& abi : abis) {
        uint64_t bytes = 0;
        for (const auto& entry : fs::directory_iterator(runtimeAndroidDir / "lib" / abi, ec)) {
            if (entry.path().extension() != ".so") continue;
            const uintmax_t size = entry.file_size(ec);
            if (!ec) bytes += size;
        }
        sizes.emplace_back(abi, bytes);
    }
    return sizes;
}

bool buildAndroidPackage(const AndroidPackage& package, CommandRunner& runner, const std::function<bool()>& cancelled,
                                   std::vector<BuildWarning>& warnings, std::string& error) {
    const bool bundle = package.format == AndroidFormat::Aab;
    if (!package.debug) {
        for (BuildWarning& warning : googlePlayWarnings(package.settings)) warnings.push_back(std::move(warning));
    }
    const AndroidToolchain tools = AndroidTools::discover(package.settings.targetSdk);
    if (!tools.ok()) {
        error = "the Android tools are missing (a prebuilt Android build needs no NDK, CMake or Gradle, but these):";
        for (const std::string& missing : tools.missing) error += "\n  - " + missing;
        return false;
    }
    std::error_code ec;
    for (const char* file : {"AndroidManifest.template.xml", "res-flat.zip", "stable-ids.txt"}) {
        if (!fs::is_regular_file(package.runtimeDir / file, ec)) {
            error = "the Android player runtime has no " + std::string(file) + " (" + package.runtimeDir.string() + ")";
            return false;
        }
    }
    const std::vector<std::string> abis = package.abis.empty() ? selectedAndroidAbis(package.settings) : package.abis;
    if (abis.empty()) {
        error = "no Android architecture is selected (Project Settings > Android > Architectures)";
        return false;
    }
    fs::remove_all(package.workDir, ec);
    fs::create_directories(package.workDir, ec);

    // Debug Package Suffix: a package the debug key signs installs beside the release one
    const std::string applicationId = package.applicationId + (package.keystore.empty() ? package.settings.debugPackageSuffix : std::string());

    // before any work: the signing key, and for a bundle the bundletool jar
    SigningKey key;
    if (!prepareSigningKey(package, tools, runner, warnings, key, error)) return false;
    fs::path bundletool = package.bundletool;
    if (bundle && bundletool.empty()) {
        bundletool = AndroidTools::bundletoolJar(cancelled, error);
        if (bundletool.empty()) {
            if (error == "cancelled") error = "Build cancelled";
            return false;
        }
    }

    // 1. the manifest
    std::string templateText, manifest;
    if (!readText(package.runtimeDir / "AndroidManifest.template.xml", templateText)) {
        error = "cannot read the player's AndroidManifest.template.xml";
        return false;
    }
    if (!writeAndroidManifest(package, templateText, manifest, error)) return false;
    const fs::path manifestPath = package.workDir / "AndroidManifest.xml";
    if (!io::writeFileAtomic(manifestPath, manifest).ok()) {
        error = "cannot write " + manifestPath.string();
        return false;
    }

    // 2. the icons (every density, round and adaptive) and the network security config the manifest
    // names, compiled into flat files of their own
    const AndroidProjectSettings& settings = package.settings;
    std::vector<std::string> flats;
    {
        AndroidIcons icons;
        if (!writeAndroidLauncherIcons(settings, package.projectPath, package.workDir / "res", "ic_launcher_game", icons, error)) return false;
        const fs::path securityConfig = package.workDir / "res" / "xml" / (std::string(kAndroidNetworkSecurityConfig) + ".xml");
        fs::create_directories(securityConfig.parent_path(), ec);
        if (!io::writeFileAtomic(securityConfig, Exporter::androidNetworkSecurityConfig(package.allowInsecureHttp)).ok()) {
            error = "cannot write " + securityConfig.string();
            return false;
        }
        const fs::path flatZip = package.workDir / "res-flat-game.zip";
        if (!run(runner, {tools.aapt2.path.string(), "compile", "--dir", (package.workDir / "res").string(), "-o", flatZip.string()},
                 package.workDir, error))
            return false;
        flats.push_back(flatZip.string());
    }
    if (cancelled()) {
        error = "Build cancelled";
        return false;
    }

    // 3. the game's content as assets/game (an Android Compile build's: the assets root), without
    // the names Android's asset filter leaves out
    const fs::path assets = package.workDir / "assets";
    const fs::path contentRoot = package.contentFolder.empty() ? assets : assets / package.contentFolder;
    if (!copyTree(package.contentDir, contentRoot, error)) return false;
    std::vector<std::string> content, ignored;
    for (auto it = fs::recursive_directory_iterator(assets, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string relative = FileUtils::pathToGenericUtf8(it->path().lexically_relative(assets));
        if (isIgnoredAndroidAsset(FileUtils::pathToUtf8(it->path().filename()))) {
            // named as the content has it (below assets/game)
            ignored.push_back(FileUtils::pathToGenericUtf8(it->path().lexically_relative(contentRoot)));
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(ec)) content.push_back(relative);
    }
    for (const std::string& relative : ignored) fs::remove_all(contentRoot / FileUtils::pathFromUtf8(relative), ec);
    if (!ignored.empty()) {
        std::string list;
        for (size_t i = 0; i < ignored.size() && i < 5; i++) list += (i ? ", " : "") + ignored[i];
        if (ignored.size() > 5) list += " and " + std::to_string(ignored.size() - 5) + " more";
        warnings.push_back({"W-ANDROID-ASSET-IGNORED", "Android packages leave out hidden and version control files: " + list +
                                                           " (rename them if the game reads them)"});
    }

    // 4. the link: the player's resources with their stable ids; an APK's content goes with them,
    // a bundle's into the asset pack (5)
    const fs::path linked = package.workDir / (bundle ? "base-proto.zip" : "base.apk");
    std::vector<std::string> link = {tools.aapt2.path.string(), "link", "-I", tools.androidJar.string(), "--manifest", manifestPath.string(),
                                     "--stable-ids", (package.runtimeDir / "stable-ids.txt").string(), "--rename-manifest-package",
                                     applicationId, "--min-sdk-version", std::to_string(settings.minSdk), "--target-sdk-version",
                                     std::to_string(settings.targetSdk), "--version-code", std::to_string(package.versionCode),
                                     "--version-name", package.versionName, "--auto-add-overlay", "-o", linked.string()};
    if (bundle) link.push_back("--proto-format");
    else {
        link.push_back("-A");
        link.push_back(assets.string());
    }
    link.push_back((package.runtimeDir / "res-flat.zip").string());
    for (const std::string& flat : flats) {
        link.push_back("-R");
        link.push_back(flat);
    }
    if (!run(runner, link, package.workDir, error)) return false;
    if (cancelled()) {
        error = "Build cancelled";
        return false;
    }

    // a module's entries from aapt2's output (a bundle module keeps its manifest under manifest/);
    // JASPER_TEST_ANDROID_DROP_ENTRY leaves one out, for the content check's test
    const char* dropVariable = std::getenv("JASPER_TEST_ANDROID_DROP_ENTRY");
    const std::string dropEntry = dropVariable ? dropVariable : "";
    auto copyLinked = [&](const fs::path& from, ZipWriter& writer, bool assetPack) -> bool {
        ZipReader zip;
        if (!zip.open(from, error)) return false;
        for (const ZipEntryInfo& entry : zip.entries()) {
            if (entry.directory || entry.name == dropEntry) continue;
            // an asset pack holds assets alone
            if (assetPack && entry.name == "resources.pb") continue;
            std::vector<uint8_t> bytes;
            if (!zip.read(entry.name, bytes, error)) return false;
            std::string name = entry.name;
            if (bundle && name == "AndroidManifest.xml") name = "manifest/AndroidManifest.xml";
            const bool store = entry.stored || name == "resources.arsc";
            if (!writer.add(name, bytes.data(), bytes.size(), store, error)) return false;
        }
        return true;
    };

    // the code: the dex files, and the libraries of the selected ABIs (stored, not compressed)
    const fs::path assembled = package.workDir / (bundle ? "base.zip" : "unaligned.apk");
    ZipWriter writer;
    if (!writer.open(assembled, error)) return false;
    if (!copyLinked(linked, writer, false)) return false;
    for (const auto& entry : fs::directory_iterator(package.runtimeDir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.rfind("classes", 0) != 0 || entry.path().extension() != ".dex") continue;
        if (!writer.addFile(bundle ? "dex/" + name : name, entry.path(), false, error)) return false;
    }
    size_t libraries = 0;
    const bool compressLibraries = compressesNativeLibraries(package);
    for (const std::string& abi : abis) {
        const auto own = package.nativeLibraries.find(abi);
        if (own != package.nativeLibraries.end()) {
            for (const fs::path& library : own->second) {
                if (!writer.addFile("lib/" + abi + "/" + library.filename().string(), library, !compressLibraries, error)) return false;
                libraries++;
            }
            continue;
        }
        const fs::path dir = package.runtimeDir / "lib" / abi;
        if (!fs::is_directory(dir, ec)) {
            error = "the Android player runtime has no " + abi + " libraries (lib/" + abi + ")";
            return false;
        }
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.path().extension() != ".so") continue;
            if (!writer.addFile("lib/" + abi + "/" + entry.path().filename().string(), entry.path(), !compressLibraries, error)) return false;
            libraries++;
        }
    }
    if (!writer.finish(error)) return false;
    if (libraries == 0) {
        error = "the Android player runtime has no native libraries";
        return false;
    }

    // every content file in the finished package, at `prefix` + its path below assets/
    auto checkContent = [&](const std::string& prefix) -> bool {
        ZipReader zip;
        if (!zip.open(package.output, error)) return false;
        std::set<std::string> names;
        for (const ZipEntryInfo& entry : zip.entries()) names.insert(entry.name);
        std::vector<std::string> missing;
        for (const std::string& relative : content)
            if (!names.count(prefix + relative)) missing.push_back(prefix + relative);
        if (missing.empty()) return true;
        error = package.output.filename().string() + " lacks " + std::to_string(missing.size()) + " file(s) of the game's content:";
        for (size_t i = 0; i < missing.size() && i < 20; i++) error += "\n  - " + missing[i];
        if (missing.size() > 20) error += "\n  (and " + std::to_string(missing.size() - 20) + " more)";
        return false;
    };

    if (bundle) {
        // 5. a bundle: the content as the install-time asset pack (Play Asset Delivery: the base
        // module stays under Google Play's 200 MB; the pack installs with the app, read through
        // AAssetManager at the same paths), bundletool builds it, jarsigner signs it
        const fs::path packManifest = package.workDir / "game_content-manifest.xml";
        const std::string packXml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\"\n"
            "    xmlns:dist=\"http://schemas.android.com/apk/distribution\"\n"
            "    package=\"" + Exporter::escapeXml(applicationId) + "\" split=\"" + kAndroidContentPack + "\">\n"
            "    <dist:module dist:type=\"asset-pack\">\n"
            "        <dist:fusing dist:include=\"true\" />\n"
            "        <dist:delivery>\n"
            "            <dist:install-time />\n"
            "        </dist:delivery>\n"
            "    </dist:module>\n"
            "</manifest>\n";
        if (!io::writeFileAtomic(packManifest, packXml).ok()) {
            error = "cannot write " + packManifest.string();
            return false;
        }
        const fs::path packLinked = package.workDir / "game_content-proto.zip";
        if (!run(runner, {tools.aapt2.path.string(), "link", "--proto-format", "-I", tools.androidJar.string(), "--manifest", packManifest.string(),
                          "-A", assets.string(), "-o", packLinked.string()},
                 package.workDir, error))
            return false;
        const fs::path packModule = package.workDir / (std::string(kAndroidContentPack) + ".zip");
        ZipWriter packWriter;
        if (!packWriter.open(packModule, error) || !copyLinked(packLinked, packWriter, true) || !packWriter.finish(error)) return false;

        const fs::path unsignedBundle = package.workDir / "unsigned.aab";
        std::vector<std::string> build = {tools.java.path.string(), "-jar", bundletool.string(), "build-bundle",
                                          "--modules=" + assembled.string() + "," + packModule.string(), "--output=" + unsignedBundle.string(),
                                          "--overwrite"};
        for (const auto& [where, file] : package.bundleMetadata) build.push_back("--metadata-file=" + where + ":" + file.string());
        if (!run(runner, build, package.workDir, error)) return false;
        // (no -sigalg: the one that fits the key, which may be EC)
        if (!run(runner, {tools.jarsigner.path.string(), "-keystore", key.keystore.string(), "-storepass:file", key.storeSecret.path.string(),
                          "-keypass:file", key.keySecret.path.string(), "-digestalg", "SHA-256", "-signedjar",
                          package.output.string(), unsignedBundle.string(), key.alias},
                 package.workDir, error))
            return false;
        return checkContent(std::string(kAndroidContentPack) + "/assets/");
    }

    // 5. an APK: aligned (native libraries on 16 KB pages), signed, verified
    const fs::path aligned = package.workDir / "aligned.apk";
    if (!run(runner, {tools.zipalign.path.string(), "-P", "16", "-f", "4", assembled.string(), aligned.string()}, package.workDir, error))
        return false;
    std::vector<std::string> sign = AndroidTools::apksignerCommand(tools);
    sign.insert(sign.end(), {"sign", "--ks", key.keystore.string(), "--ks-key-alias", key.alias, "--ks-pass", "file:" + key.storeSecret.path.string(),
                             "--key-pass", "file:" + key.keySecret.path.string(), "--v2-signing-enabled", "true", "--v3-signing-enabled", "true"});
    // devices before Android 7 (API 24) read only v1 signatures
    sign.push_back("--v1-signing-enabled");
    sign.push_back(settings.minSdk < 24 ? "true" : "false");
    sign.push_back("--out");
    sign.push_back(package.output.string());
    sign.push_back(aligned.string());
    if (!run(runner, sign, package.workDir, error)) return false;
    fs::remove(package.output.string() + ".idsig", ec);
    std::vector<std::string> verify = AndroidTools::apksignerCommand(tools);
    verify.insert(verify.end(), {"verify", "--verbose", package.output.string()});
    if (!run(runner, verify, package.workDir, error)) return false;
    return checkContent("assets/");
}


bool signAndroidPackage(const AndroidPackage& package, const fs::path& unsignedPackage, CommandRunner& runner, std::vector<BuildWarning>& warnings,
                        std::string& error) {
    const AndroidToolchain tools = AndroidTools::discover(package.settings.targetSdk);
    if (!tools.ok()) {
        error = "the Android tools are missing:";
        for (const std::string& missing : tools.missing) error += "\n  - " + missing;
        return false;
    }
    std::error_code ec;
    fs::create_directories(package.workDir, ec);
    SigningKey key;
    if (!prepareSigningKey(package, tools, runner, warnings, key, error)) return false;
    if (package.format == AndroidFormat::Aab)
        return run(runner, {tools.jarsigner.path.string(), "-keystore", key.keystore.string(), "-storepass:file", key.storeSecret.path.string(),
                            "-keypass:file", key.keySecret.path.string(), "-digestalg", "SHA-256", "-signedjar", package.output.string(),
                            unsignedPackage.string(), key.alias},
                   package.workDir, error);
    const fs::path aligned = package.workDir / "aligned.apk";
    if (!run(runner, {tools.zipalign.path.string(), "-P", "16", "-f", "4", unsignedPackage.string(), aligned.string()}, package.workDir, error))
        return false;
    std::vector<std::string> sign = AndroidTools::apksignerCommand(tools);
    sign.insert(sign.end(), {"sign", "--ks", key.keystore.string(), "--ks-key-alias", key.alias, "--ks-pass", "file:" + key.storeSecret.path.string(),
                             "--key-pass", "file:" + key.keySecret.path.string(), "--v2-signing-enabled", "true", "--v3-signing-enabled", "true",
                             "--v1-signing-enabled", package.settings.minSdk < 24 ? "true" : "false", "--out", package.output.string(),
                             aligned.string()});
    if (!run(runner, sign, package.workDir, error)) return false;
    fs::remove(package.output.string() + ".idsig", ec);
    return true;
}

// ---------------------------------------------------------------- the template route (S103 R10, R11)

bool writeTemplateManifest(const AndroidPackage& package, const std::string& merged, const std::vector<std::string>& expected,
                           std::string& manifest, std::string& error) {
    manifest = merged;
    auto expects = [&expected](const char* setting) { return std::find(expected.begin(), expected.end(), setting) != expected.end(); };
    auto replaceSentinel = [&](const std::string& sentinel, const std::string& value, size_t count, const char* setting) {
        size_t found = 0;
        for (size_t at = manifest.find(sentinel); at != std::string::npos; at = manifest.find(sentinel, at)) {
            manifest.replace(at, sentinel.size(), value);
            at += value.size();
            found++;
        }
        if (found != count) {
            error = std::string("the Android template's manifest has ") + std::to_string(found) + " " + setting + " sentinel(s), not " +
                    std::to_string(count) + ": Rebuild Android Template";
            return false;
        }
        return true;
    };
    if (expects(androidtemplate::SETTING_LABEL) &&
        !replaceSentinel(std::string("\"") + androidtemplate::SENTINEL_LABEL + "\"", "\"" + Exporter::escapeXml(package.label) + "\"", 2, "label"))
        return false;
    if (expects(androidtemplate::SETTING_FULLSCREEN)) {
        const bool fullscreen = package.settings.fullscreen;
        if (!replaceSentinel(std::string("\"") + androidtemplate::SENTINEL_THEME + "\"", fullscreen ? "\"@style/AppTheme\"" : "\"@style/AppThemeWindowed\"", 1,
                             "theme") ||
            !replaceSentinel(std::string("\"") + androidtemplate::SENTINEL_FULLSCREEN + "\"", fullscreen ? "\"true\"" : "\"false\"", 1, "fullscreen"))
            return false;
    }
    if (expects(androidtemplate::SETTING_KEEP_SCREEN_ON) &&
        !replaceSentinel(std::string("\"") + androidtemplate::SENTINEL_KEEP_SCREEN_ON + "\"", package.presentation.keepScreenOn ? "\"true\"" : "\"false\"",
                         1, "keep-screen-on"))
        return false;
    if (expects(androidtemplate::SETTING_ORIENTATION)) {
        bool unsupported = false;
        const std::string orientation = PlatformRules::androidManifestOrientation(PlatformRules::androidRequestedOrientation(
            package.presentation.defaultOrientation, package.presentation.effectiveAllowedOrientations(), &unsupported));
        if (unsupported)
            Out::warning("Android cannot restrict auto-rotation to the allowed orientations of Player settings; the package allows all four (fullUser)");
        const size_t name = manifest.find("\"com.jaspergameengine.jasperengine.MainActivity\"");
        if (name == std::string::npos) {
            error = "the Android template's manifest has no player activity: Rebuild Android Template";
            return false;
        }
        if (!orientation.empty()) {
            // right after the activity's name attribute, as the player's template writes it
            const size_t end = name + std::string("\"com.jaspergameengine.jasperengine.MainActivity\"").size();
            manifest.insert(end, "\n            android:screenOrientation=\"" + orientation + "\"");
        }
    }
    return true;
}

bool buildAndroidPackageFromTemplate(const AndroidPackage& package, const fs::path& templateDir, CommandRunner& runner,
                                     const std::function<bool()>& cancelled, std::vector<BuildWarning>& warnings, std::string& error) {
    const bool bundle = package.format == AndroidFormat::Aab;
    const AndroidToolchain tools = AndroidTools::discover(package.settings.targetSdk);
    if (!tools.ok()) {
        error = "the Android tools are missing:";
        for (const std::string& missing : tools.missing) error += "\n  - " + missing;
        return false;
    }
    std::string metaText;
    if (!readText(templateDir / "template.json", metaText)) {
        error = "the Android template has no template.json (" + templateDir.string() + ")";
        return false;
    }
    const nlohmann::json meta = nlohmann::json::parse(metaText, nullptr, false);
    if (!meta.is_object()) {
        error = "the Android template's template.json does not parse: Rebuild Android Template";
        return false;
    }
    if (meta.value("application_id", "") != package.applicationId) {
        error = "the Android template is for " + meta.value("application_id", std::string("?")) + ", not " + package.applicationId + ": Rebuild Android Template";
        return false;
    }
    std::vector<std::string> expected;
    if (meta.contains("expected_sentinels") && meta["expected_sentinels"].is_array())
        for (const nlohmann::json& setting : meta["expected_sentinels"]) expected.push_back(setting.get<std::string>());
    const nlohmann::json gradle = meta.value("gradle", nlohmann::json::object());
    const std::vector<std::string> abis = package.abis.empty() ? selectedAndroidAbis(package.settings) : package.abis;
    if (abis.empty()) {
        error = "no Android architecture is selected (Project Settings > Android > Architectures)";
        return false;
    }
    std::error_code ec;
    fs::remove_all(package.workDir, ec);
    fs::create_directories(package.workDir, ec);

    SigningKey key;
    if (!prepareSigningKey(package, tools, runner, warnings, key, error)) return false;
    fs::path bundletool = package.bundletool;
    if (bundle && bundletool.empty()) {
        bundletool = AndroidTools::bundletoolJar(cancelled, error);
        if (bundletool.empty()) {
            if (error == "cancelled") error = "Build cancelled";
            return false;
        }
    }

    // 1. the manifest: the template's merged one, the per-build values where its sentinels are
    std::string merged, manifest;
    if (!readText(templateDir / "manifest" / "AndroidManifest.xml", merged)) {
        error = "the Android template has no merged manifest: Rebuild Android Template";
        return false;
    }
    if (!writeTemplateManifest(package, merged, expected, manifest, error)) return false;
    const fs::path manifestPath = package.workDir / "AndroidManifest.xml";
    if (!io::writeFileAtomic(manifestPath, manifest).ok()) {
        error = "cannot write " + manifestPath.string();
        return false;
    }

    // 2. the icons, compiled as AGP compiles the module's resources (a debug variant's PNGs uncrunched), over the
    // template's placeholders of the same names
    std::set<std::string> provided;
    std::vector<std::string> iconFlats;
    {
        AndroidIcons icons;
        if (!writeAndroidLauncherIcons(package.settings, package.projectPath, package.workDir / "res", androidtemplate::ICON_NAME, icons, error))
            return false;
        for (const std::string& file : icons.files) provided.insert(fs::path(file).stem().string());
        if (!icons.files.empty()) {
            const fs::path flatZip = package.workDir / "icons-flat.zip";
            std::vector<std::string> compile = {tools.aapt2.path.string(), "compile", "--legacy", "--dir", (package.workDir / "res").string(), "-o",
                                                flatZip.string()};
            if (package.debug) compile.insert(compile.begin() + 2, "--no-crunch");
            if (!run(runner, compile, package.workDir, error)) return false;
            iconFlats.push_back(flatZip.string());
        }
    }
    // the template's compiled resources, a zip per layer (AGP's overlay order; one argument each, whatever their
    // count), the placeholders the build's icons replace left out
    std::vector<std::string> flats;
    {
        std::vector<fs::path> layers;
        for (const auto& entry : fs::directory_iterator(templateDir / "res" / "layers", ec)) layers.push_back(entry.path());
        std::sort(layers.begin(), layers.end());
        if (layers.empty()) {
            error = "the Android template has no compiled resources: Rebuild Android Template";
            return false;
        }
        for (const fs::path& layer : layers) {
            std::vector<fs::path> files;
            for (const auto& entry : fs::directory_iterator(layer, ec)) files.push_back(entry.path());
            std::sort(files.begin(), files.end());
            const fs::path zipPath = package.workDir / ("res-layer-" + layer.filename().string() + ".zip");
            ZipWriter zip;
            if (!zip.open(zipPath, error)) return false;
            for (const fs::path& file : files) {
                // <config>_<name>.<ext>.flat
                const std::string flat = file.filename().string();
                const size_t underscore = flat.find('_');
                if (layer == layers.back() && underscore != std::string::npos && flat.rfind("mipmap", 0) == 0) {
                    std::string name = flat.substr(underscore + 1);
                    name = name.substr(0, name.find('.'));
                    if (provided.count(name)) continue;
                }
                if (!zip.addFile(flat, file, true, error)) return false;
            }
            if (!zip.finish(error)) return false;
            flats.push_back(zipPath.string());
        }
    }
    if (cancelled()) {
        error = "Build cancelled";
        return false;
    }

    // 3. the assets: the SDKs' (the template's), then the game's content (at the assets root, or below contentFolder),
    // which may not replace one of them
    const fs::path assets = package.workDir / "assets";
    const fs::path sdkAssets = bundle ? templateDir / "bundle" / "assets" : templateDir / "assets";
    if (fs::is_directory(sdkAssets, ec) && !copyTree(sdkAssets, assets, error)) return false;
    const fs::path gameAssets = bundle ? package.workDir / "pack-assets" : assets;
    const fs::path contentRoot = package.contentFolder.empty() ? gameAssets : gameAssets / package.contentFolder;
    const std::string contentPrefix = package.contentFolder.empty() ? "" : package.contentFolder + "/";
    std::vector<std::string> content;
    for (auto it = fs::recursive_directory_iterator(package.contentDir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const std::string relative = FileUtils::pathToGenericUtf8(it->path().lexically_relative(package.contentDir));
        if (isIgnoredAndroidAsset(FileUtils::pathToUtf8(it->path().filename()))) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            warnings.push_back({"W-ANDROID-ASSET-IGNORED", "Android packages leave out hidden and version control files: " + relative +
                                                               " (rename it if the game reads it)"});
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        const fs::path target = contentRoot / it->path().lexically_relative(package.contentDir);
        if (fs::exists(target, ec)) {
            error = "the game's content has assets/" + contentPrefix + relative + ", which an Android SDK of this project ships too";
            return false;
        }
        fs::create_directories(target.parent_path(), ec);
        fs::copy_file(it->path(), target, ec);
        if (ec) {
            error = "cannot copy " + it->path().string() + ": " + ec.message();
            return false;
        }
        content.push_back(contentPrefix + relative);
    }

    // 4. the link, with the template's ids
    const fs::path linked = package.workDir / (bundle ? "base-proto.zip" : "base.apk");
    std::vector<std::string> link = {tools.aapt2.path.string(), "link", "-I", tools.androidJar.string(), "--manifest", manifestPath.string(),
                                     "--stable-ids", (templateDir / "res" / "stable-ids.txt").string(), "--version-code",
                                     std::to_string(package.versionCode), "--version-name", package.versionName, "--replace-version",
                                     "--auto-add-overlay", "--no-version-vectors", "-o", linked.string()};
    if (bundle) link.push_back("--proto-format");
    else {
        link.push_back("-A");
        link.push_back(assets.string());
    }
    for (const std::string& flat : flats) {
        link.push_back("-R");
        link.push_back(flat);
    }
    for (const std::string& flat : iconFlats) {
        link.push_back("-R");
        link.push_back(flat);
    }
    if (!run(runner, link, package.workDir, error)) return false;
    // a release APK's resource files under short names, as AGP's optimize step leaves them in the template's
    if (!bundle && gradle.value("resourcePathsShortened", false)) {
        const fs::path optimized = package.workDir / "base-optimized.apk";
        if (!run(runner, {tools.aapt2.path.string(), "optimize", "--shorten-resource-paths", "-o", optimized.string(), linked.string()}, package.workDir,
                 error))
            return false;
        if (!io::renameWithRetry(optimized, linked, ec)) {
            error = "cannot replace " + linked.string() + ": " + ec.message();
            return false;
        }
    }
    if (cancelled()) {
        error = "Build cancelled";
        return false;
    }

    // 5. the module: the link's entries, the template's dex in order, its Java resources, the libraries
    const fs::path assembled = package.workDir / (bundle ? "base.zip" : "unaligned.apk");
    ZipWriter writer;
    if (!writer.open(assembled, error)) return false;
    {
        ZipReader zip;
        if (!zip.open(linked, error)) return false;
        for (const ZipEntryInfo& entry : zip.entries()) {
            if (entry.directory) continue;
            std::vector<uint8_t> bytes;
            if (!zip.read(entry.name, bytes, error)) return false;
            std::string name = entry.name;
            if (bundle && name == "AndroidManifest.xml") name = "manifest/AndroidManifest.xml";
            if (bundle && name.rfind("assets/", 0) == 0) continue;
            if (!writer.add(name, bytes.data(), bytes.size(), entry.stored || name == "resources.arsc", error)) return false;
        }
    }
    if (bundle) {
        for (auto it = fs::recursive_directory_iterator(assets, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            if (!writer.addFile("assets/" + FileUtils::pathToGenericUtf8(it->path().lexically_relative(assets)), it->path(), false, error)) return false;
        }
    }
    std::vector<fs::path> dexes;
    for (const auto& entry : fs::directory_iterator(templateDir / "dex", ec))
        if (entry.path().extension() == ".dex") dexes.push_back(entry.path());
    // classes.dex, classes2.dex, ... classes10.dex: by number, never renumbered
    auto dexNumber = [](const fs::path& path) {
        const std::string stem = path.stem().string();
        return stem == "classes" ? 1 : std::atoi(stem.substr(7).c_str());
    };
    std::sort(dexes.begin(), dexes.end(), [&](const fs::path& a, const fs::path& b) { return dexNumber(a) < dexNumber(b); });
    if (dexes.empty()) {
        error = "the Android template has no dex: Rebuild Android Template";
        return false;
    }
    for (const fs::path& dex : dexes)
        if (!writer.addFile((bundle ? "dex/" : "") + dex.filename().string(), dex, false, error)) return false;
    const fs::path javaResources = bundle ? templateDir / "bundle" / "root" : templateDir / "javares";
    for (auto it = fs::recursive_directory_iterator(javaResources, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string relative = FileUtils::pathToGenericUtf8(it->path().lexically_relative(javaResources));
        if (!writer.addFile((bundle ? "root/" : "") + relative, it->path(), false, error)) return false;
    }
    const bool storeLibraries = bundle || gradle.value("nativeLibrariesStored", true);
    for (const std::string& abi : abis) {
        const auto ours = package.nativeLibraries.find(abi);
        if (ours == package.nativeLibraries.end() || ours->second.empty()) {
            error = "the build made no " + abi + " native libraries for the Android template's slots";
            return false;
        }
        std::set<std::string> names;
        for (const fs::path& library : ours->second) {
            names.insert(library.filename().string());
            if (!writer.addFile("lib/" + abi + "/" + library.filename().string(), library, storeLibraries, error)) return false;
        }
        for (const auto& entry : fs::directory_iterator(templateDir / "lib" / abi, ec)) {
            const std::string name = entry.path().filename().string();
            if (names.count(name)) {
                error = "an Android SDK of this project ships lib/" + abi + "/" + name + ", which the game's build makes too";
                return false;
            }
            if (!writer.addFile("lib/" + abi + "/" + name, entry.path(), storeLibraries, error)) return false;
        }
        ec.clear();
    }
    if (!writer.finish(error)) return false;

    auto checkContent = [&](const std::string& prefix) -> bool {
        ZipReader zip;
        if (!zip.open(package.output, error)) return false;
        std::set<std::string> names;
        for (const ZipEntryInfo& entry : zip.entries()) names.insert(entry.name);
        std::vector<std::string> missing;
        for (const std::string& relative : content)
            if (!names.count(prefix + relative)) missing.push_back(prefix + relative);
        if (missing.empty()) return true;
        error = package.output.filename().string() + " lacks " + std::to_string(missing.size()) + " file(s) of the game's content:";
        for (size_t i = 0; i < missing.size() && i < 20; i++) error += "\n  - " + missing[i];
        return false;
    };

    if (bundle) {
        // 6. the asset pack (the template's manifest, the content), bundletool with the template's config and
        // metadata, the template's BundleConfig.pb, jarsigner
        const fs::path packModule = package.workDir / (std::string(kAndroidContentPack) + ".zip");
        {
            ZipWriter pack;
            if (!pack.open(packModule, error)) return false;
            if (!pack.addFile("manifest/AndroidManifest.xml", templateDir / "bundle" / "game_content" / "AndroidManifest.xml", false, error)) return false;
            for (auto it = fs::recursive_directory_iterator(gameAssets, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                const std::string relative = FileUtils::pathToGenericUtf8(it->path().lexically_relative(gameAssets));
                if (relative.find("/.") != std::string::npos || isIgnoredAndroidAsset(it->path().filename().string())) continue;
                if (!pack.addFile("assets/" + relative, it->path(), false, error)) return false;
            }
            if (!pack.finish(error)) return false;
        }
        std::vector<std::string> build = {tools.java.path.string(), "-jar", bundletool.string(), "build-bundle",
                                          "--modules=" + assembled.string() + "," + packModule.string(),
                                          "--config=" + (templateDir / "bundle" / "BundleConfig.json").string(),
                                          "--output=" + (package.workDir / "unsigned.aab").string(), "--overwrite"};
        const fs::path metadata = templateDir / "bundle" / "metadata";
        for (auto it = fs::recursive_directory_iterator(metadata, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            build.push_back("--metadata-file=" + FileUtils::pathToGenericUtf8(it->path().lexically_relative(metadata)) + ":" + it->path().string());
        }
        // the build's libraries' native debug metadata (S103 R5), in the slots' place
        for (const auto& [where, file] : package.bundleMetadata) build.push_back("--metadata-file=" + where + ":" + file.string());
        if (!run(runner, build, package.workDir, error)) return false;
        // the config as the template's bundle has it (bundletool writes its own version into the one it makes)
        const fs::path configured = package.workDir / "configured.aab";
        {
            ZipReader built;
            ZipWriter out;
            if (!built.open(package.workDir / "unsigned.aab", error) || !out.open(configured, error)) return false;
            for (const ZipEntryInfo& entry : built.entries()) {
                if (entry.directory) continue;
                if (entry.name == "BundleConfig.pb") {
                    if (!out.addFile(entry.name, templateDir / "bundle" / "BundleConfig.pb", false, error)) return false;
                    continue;
                }
                std::vector<uint8_t> bytes;
                if (!built.read(entry.name, bytes, error) || !out.add(entry.name, bytes.data(), bytes.size(), entry.stored, error)) return false;
            }
            if (!out.finish(error)) return false;
        }
        if (!run(runner, {tools.jarsigner.path.string(), "-keystore", key.keystore.string(), "-storepass:file", key.storeSecret.path.string(),
                          "-keypass:file", key.keySecret.path.string(), "-digestalg", "SHA-256", "-signedjar", package.output.string(),
                          configured.string(), key.alias},
                 package.workDir, error))
            return false;
        return checkContent(std::string(kAndroidContentPack) + "/assets/");
    }

    // 6. an APK: aligned, signed, verified
    const fs::path aligned = package.workDir / "aligned.apk";
    if (!run(runner, {tools.zipalign.path.string(), "-P", "16", "-f", "4", assembled.string(), aligned.string()}, package.workDir, error)) return false;
    std::vector<std::string> sign = AndroidTools::apksignerCommand(tools);
    sign.insert(sign.end(), {"sign", "--ks", key.keystore.string(), "--ks-key-alias", key.alias, "--ks-pass", "file:" + key.storeSecret.path.string(),
                             "--key-pass", "file:" + key.keySecret.path.string(), "--v2-signing-enabled", "true", "--v3-signing-enabled", "true",
                             "--v1-signing-enabled", package.settings.minSdk < 24 ? "true" : "false", "--out", package.output.string(),
                             aligned.string()});
    if (!run(runner, sign, package.workDir, error)) return false;
    fs::remove(package.output.string() + ".idsig", ec);
    std::vector<std::string> verify = AndroidTools::apksignerCommand(tools);
    verify.insert(verify.end(), {"verify", "--verbose", package.output.string()});
    if (!run(runner, verify, package.workDir, error)) return false;
    return checkContent("assets/");
}

}  // namespace jasperengine::editor::platform
