// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "AndroidSdkTemplate.h"

#include "Exporter.h"
#include "HostServices.h"
#include "Out.h"
#include "export/AndroidNativeBuild.h"
#include "players/PlayerRuntimes.h"
#include "toolchains/Toolchains.h"
#include "util/CppIdentifier.h"
#include "util/NativePluginMerge.h"
#include "io/AtomicFile.h"
#include "platform/AndroidIcons.h"
#include "platform/AndroidPackager.h"
#include "util/CommandRunner.h"
#include "util/FileUtils.h"
#include "util/NativeExportAndroid.h"
#include "util/NativePlugins.h"
#include "util/PlatformRules.h"
#include "util/Sha256.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace jasperengine::editor::platform::androidtemplate {

namespace {

    bool templateReadText(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    bool templateWrite(const fs::path& path, const std::string& text, std::string& error) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        io::AtomicWriteOptions options;
        options.durability = io::Durability::Cache;
        const io::WriteResult written = io::writeFileAtomic(path, text, options);
        if (!written.ok()) {
            error = "cannot write " + path.string() + ": " + written.message;
            return false;
        }
        return true;
    }

    void templateReplaceAll(std::string& text, const std::string& marker, const std::string& value) {
        for (size_t at = text.find(marker); at != std::string::npos; at = text.find(marker, at + value.size()))
            text.replace(at, marker.size(), value);
    }

    std::string templateTrimmed(std::string text) {
        text.erase(0, text.find_first_not_of(" \t\r\n"));
        text.erase(text.find_last_not_of(" \t\r\n") + 1);
        return text;
    }

    std::vector<std::string> templateNonEmpty(const std::vector<std::string>& lines) {
        std::vector<std::string> out;
        for (const std::string& line : lines) {
            const std::string trimmed = templateTrimmed(line);
            if (!trimmed.empty()) out.push_back(trimmed);
        }
        return out;
    }

    std::string templateLower(std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // The files of a folder, relative and sorted (generic separators); hidden files and build folders left out
    std::vector<std::string> templateFilesBelow(const fs::path& root) {
        std::vector<std::string> files;
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return files;
        for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string name = FileUtils::pathToUtf8(it->path().filename());
            const bool directory = it->is_directory(ec);
            if (name.empty() || name[0] == '.' || (directory && name == "build")) {
                if (directory) it.disable_recursion_pending();
                continue;
            }
            if (!directory && it->is_regular_file(ec)) files.push_back(FileUtils::pathToGenericUtf8(it->path().lexically_relative(root)));
        }
        std::sort(files.begin(), files.end());
        return files;
    }

    // What the flat android/ folder holds that Gradle reads (S103 R7): sources, libraries, resources, the manifest, the
    // R8 rules and the Gradle plugin config files (its top-level .json files). A README or notes are no input.
    bool templateFlatInput(const std::string& file) {
        const std::string lower = templateLower(file);
        const size_t dot = lower.rfind('.');
        const std::string ext = dot == std::string::npos ? "" : lower.substr(dot);
        if (ext == ".java" || ext == ".kt" || ext == ".aar" || ext == ".jar") return true;
        if (lower.rfind("res/", 0) == 0) return true;
        if (lower == "androidmanifest.xml" || lower == "proguard-rules.pro") return true;
        return lower.find('/') == std::string::npos && ext == ".json";
    }

}

const std::vector<std::string>& iconResourceNames() {
    static const std::vector<std::string> names = {std::string(ICON_NAME), std::string(ICON_NAME) + "_round",
                                                   std::string(ICON_NAME) + "_foreground", std::string(ICON_NAME) + "_background"};
    return names;
}

// ---------------------------------------------------------------- R7

bool depsDocument(const Inputs& inputs, nlohmann::json& document, std::string& error) {
    using nlohmann::json;
    const AndroidProjectSettings& s = inputs.settings;
    document = json::object();
    document["schema"] = 1;
    json android = json::object();
    android["gradle_dependencies"] = templateNonEmpty(s.gradleDependencies);
    android["gradle_repositories"] = templateNonEmpty(s.gradleRepositories);
    android["gradle_plugins"] = templateNonEmpty(s.gradlePlugins);
    android["gradle_properties"] = templateNonEmpty(s.gradleProperties);
    // the manifest text as the merger reads it (line ends do not matter)
    std::string manifestXml = s.manifestXml, applicationXml = s.manifestApplicationXml;
    manifestXml.erase(std::remove(manifestXml.begin(), manifestXml.end(), '\r'), manifestXml.end());
    applicationXml.erase(std::remove(applicationXml.begin(), applicationXml.end(), '\r'), applicationXml.end());
    android["manifest_xml"] = templateTrimmed(manifestXml);
    android["manifest_application_xml"] = templateTrimmed(applicationXml);
    document["android"] = android;

    // the flat plugins/native/android folder: each input file's sha256
    json files = json::object();
    const fs::path flat = inputs.projectPath / NativePlugins::relativeRoot() / "android";
    for (const std::string& file : templateFilesBelow(flat)) {
        if (!templateFlatInput(file)) continue;
        std::string hex;
        if (!sha256File(flat / FileUtils::pathFromUtf8(file), hex, &error)) {
            error = "cannot read plugins/native/android/" + file + ": " + error;
            return false;
        }
        files[file] = hex;
    }
    document["android_folder"] = files;

    // the plugin folders' merged Android result (R23)
    json plugins = json::object();
    for (const auto& [name, value] : inputs.pluginInputs) plugins[name] = value;
    document["plugin_folders"] = plugins;

    // the per-build settings that act inside Gradle (R10)
    json build = json::object();
    build["application_id"] = inputs.applicationId;
    build["min_sdk"] = s.minSdk;
    build["target_sdk"] = s.targetSdk;
    std::vector<std::string> permissions = templateNonEmpty(inputs.permissions);
    std::sort(permissions.begin(), permissions.end());
    permissions.erase(std::unique(permissions.begin(), permissions.end()), permissions.end());
    build["permissions"] = permissions;
    build["features"] = inputs.astc ? json::array({"GL_KHR_texture_compression_astc_ldr"}) : json::array();
    build["allow_backup"] = s.allowBackup;
    build["end_process_on_quit"] = s.endProcessOnQuit;
    build["cleartext"] = inputs.allowInsecureHttp ? "any" : "localhost";
    build["build_type"] = inputs.development ? "development" : "release";
    // Debug Symbols acts inside Gradle on a release build's metadata (the SDKs' libraries'); at its default the
    // fingerprint is the one a project had before the setting
    if (!inputs.development && androidnative::gradleDebugSymbolLevel(s.debugSymbols) != "FULL")
        build["debug_symbol_level"] = androidnative::gradleDebugSymbolLevel(s.debugSymbols);
    json moved = json::object();
    for (const auto& [setting, value] : inputs.moved) moved[setting] = value;
    build["moved"] = moved;
    document["build"] = build;

    json tools = json::object();
    tools["jdk"] = inputs.tools.jdk;
    tools["gradle"] = inputs.tools.gradle;
    tools["agp"] = inputs.tools.agp;
    tools["build_tools"] = inputs.tools.buildTools;
    tools["platform"] = inputs.tools.platform;
    tools["pinned"] = inputs.tools.pinned;
    document["tools"] = tools;

    json player = json::object();
    player["version"] = inputs.playerVersion;
    player["sources"] = inputs.playerSourcesSha256;
    document["player"] = player;
    return true;
}

std::string canonicalJson(const nlohmann::json& document) {
    // nlohmann's object keeps its keys sorted; dump() without indent writes no whitespace
    return document.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

std::string fingerprintOf(const nlohmann::json& document) {
    return sha256Hex(canonicalJson(document));
}

std::vector<std::string> changedInputs(const nlohmann::json& before, const nlohmann::json& after) {
    std::vector<std::string> changed;
    std::function<void(const std::string&, const nlohmann::json&, const nlohmann::json&)> walk =
        [&](const std::string& path, const nlohmann::json& a, const nlohmann::json& b) {
            if (a.is_object() && b.is_object()) {
                std::set<std::string> keys;
                for (auto it = a.begin(); it != a.end(); ++it) keys.insert(it.key());
                for (auto it = b.begin(); it != b.end(); ++it) keys.insert(it.key());
                for (const std::string& key : keys) {
                    static const nlohmann::json none;
                    const std::string child = path.empty() ? key : path + "." + key;
                    walk(child, a.contains(key) ? a[key] : none, b.contains(key) ? b[key] : none);
                }
                return;
            }
            if (a != b) changed.push_back(path);
        };
    walk("", before, after);
    return changed;
}

std::string playerSourcesSha256(const fs::path& engineDir) {
    Sha256 hash;
    const std::pair<fs::path, bool> roots[] = {{engineDir / "platform" / "android" / "java", true},
                                               {engineDir / "platform" / "android" / "java-bridge", true},
                                               {engineDir / "platform" / "android" / "player", true},
                                               {engineDir / "platform" / "android" / "template", true},
                                               {engineDir / "workspaces" / "androidstudio", true}};
    for (const auto& [root, required] : roots) {
        const std::vector<std::string> files = templateFilesBelow(root);
        if (files.empty() && required) return "";
        for (const std::string& file : files) {
            // the wrapper's scripts and jar are Gradle's own (its version and checksum are in gradle-wrapper.properties)
            if (file.rfind("gradlew", 0) == 0 || file == "gradle/wrapper/gradle-wrapper.jar") continue;
            std::string hex, error;
            if (!sha256File(root / FileUtils::pathFromUtf8(file), hex, &error)) return "";
            hash.update(FileUtils::pathToGenericUtf8(root.filename()) + "/" + file + "\n" + hex + "\n");
        }
    }
    return hash.finishHex();
}

// ---------------------------------------------------------------- a project's inputs

bool templateTools(const fs::path& engineDir, unsigned int targetSdk, ToolVersions& versions, GradleTools* where, std::string& error) {
    toolchains::ProbeContext context;
    context.androidTargetSdk = targetSdk;
    const toolchains::AndroidToolset tools = toolchains::android(context, true);
    if (!tools.ok()) {
        const std::optional<toolchains::Block> block = toolchains::blockFor(tools.problems);
        error = "the Android template build needs tools that are not installed:\n" + (block ? block->message : std::string()) +
                (block && !block->next.empty() ? "\nInstall them: " + block->next : std::string());
        return false;
    }
    versions = ToolVersions();
    versions.jdk = toolchains::probe(toolchains::JDK, context).foundVersion;
    versions.buildTools = tools.buildTools.filename().string();
    versions.platform = "android-" + std::to_string(targetSdk);
    versions.pinned = tools.pinned;
    std::string root, wrapper;
    templateReadText(engineDir / "workspaces" / "androidstudio" / "build.gradle", root);
    templateReadText(engineDir / "workspaces" / "androidstudio" / "gradle" / "wrapper" / "gradle-wrapper.properties", wrapper);
    std::smatch m;
    static const std::regex agpLine(R"(com\.android\.tools\.build:gradle:([0-9][^'"]*))");
    static const std::regex distribution(R"(gradle-([0-9][0-9.]*[0-9])-(all|bin)\.zip)");
    if (std::regex_search(root, m, agpLine)) versions.agp = m[1].str();
    if (std::regex_search(wrapper, m, distribution)) versions.gradle = m[1].str();
    if (versions.agp.empty() || versions.gradle.empty()) {
        error = "the editor's Android Gradle project names no Android Gradle plugin or Gradle version (" +
                (engineDir / "workspaces" / "androidstudio").string() + "): reinstall the editor";
        return false;
    }
    if (where) *where = {tools.sdk, tools.jdk, tools.gradleUserHome};
    return true;
}

bool projectInputs(const Project& project, const Project& settings, bool development, const ToolVersions& tools, Inputs& inputs,
                   std::string& error, bool report) {
    const AndroidProjectSettings& own = settings.getAndroidProjectSettings();
    const NativePluginMerge::Effective effective = NativePluginMerge::compute(settings);
    error = effective.errorFor("android");
    if (!error.empty()) return false;
    inputs = Inputs();
    inputs.projectPath = project.getProjectPath();
    inputs.settings = effective.android;
    inputs.pluginInputs = NativePluginMerge::androidFingerprintInputs(effective, inputs.projectPath);
    inputs.pluginModules = effective.androidModules();
    inputs.configFiles = effective.androidConfigFiles;
    // the package's id as AndroidPackager names it: a package the debug key signs takes the Debug Package Suffix
    const std::string appName = project.getName().empty() ? "jasperengine-project" : toIdentifier(project.getName());
    inputs.applicationId = Exporter::applicationIdOf(settings, BuildPlatform::Android, appName) +
                           (own.keystorePath.empty() ? own.debugPackageSuffix : std::string());
    // the template is built before the content is cooked: the code it scans is the project's own (#1133)
    inputs.permissions = Exporter::androidManifestPermissions(project, own, development, project.getProjectPath(),
                                                              Exporter::webSourceRoots(&project), report);
    for (const std::string& permission : inputs.settings.extraPermissions) inputs.permissions.push_back(permission);
    inputs.astc = !settings.getTextureSettings().androidEtc2Fallback;
    inputs.allowInsecureHttp = settings.getApplicationSettings().allowInsecureHttp;
    inputs.development = development;
    inputs.tools = tools;
    inputs.playerVersion = PlayerRuntimes::editorVersion();
    inputs.playerSourcesSha256 = playerSourcesSha256(FileUtils::getEngineDir());
    if (inputs.playerSourcesSha256.empty()) {
        error = "the editor's Android player sources are missing (" + (FileUtils::getEngineDir() / "platform" / "android").string() +
                "): reinstall the editor";
        return false;
    }
    return true;
}

std::string movedSettingValue(const Project& settings, const std::string& setting) {
    const AndroidProjectSettings& android = settings.getAndroidProjectSettings();
    const PresentationSettings& presentation = settings.getPresentationSettings();
    if (setting == SETTING_LABEL) {
        const std::string label = settings.getApplicationName(android.applicationName);
        return label.empty() ? settings.getName() : label;
    }
    if (setting == SETTING_FULLSCREEN) return android.fullscreen ? "true" : "false";
    if (setting == SETTING_KEEP_SCREEN_ON) return presentation.keepScreenOn ? "true" : "false";
    bool unsupported = false;
    return PlatformRules::androidManifestOrientation(
        PlatformRules::androidRequestedOrientation(presentation.defaultOrientation, presentation.effectiveAllowedOrientations(), &unsupported));
}

TemplateState templateState(const Project& project, bool development) {
    TemplateState state;
    ToolVersions tools;
    Inputs inputs;
    nlohmann::json deps;
    if (!templateTools(FileUtils::getEngineDir(), project.getAndroidProjectSettings().targetSdk, tools, nullptr, state.error) ||
        !projectInputs(project, project, development, tools, inputs, state.error))
        return state;
    const fs::path root = cacheRoot(project.getProjectInternalPath());
    if (!depsDocument(inputs, deps, state.error)) return state;
    // the settings a sentinel moved act inside Gradle in this project, with the values the build gives them
    state.moved = movedSettings(root, fingerprintOf(deps));
    for (const auto& [setting, rule] : state.moved) inputs.moved[setting] = movedSettingValue(project, setting);
    if (!inputs.moved.empty() && !depsDocument(inputs, deps, state.error)) return state;
    const std::string base = fingerprintOf(deps);
    state.fingerprint = base;
    std::error_code ec;
    state.cached = fs::is_directory(root / base, ec);
    std::string newest;
    const nlohmann::json newestDeps = newestTemplateDeps(root, &newest);
    state.hasTemplate = !newestDeps.is_null();
    if (state.hasTemplate && !state.cached) state.changed = changedInputs(newestDeps, deps);
    return state;
}

// ---------------------------------------------------------------- R12

fs::path cacheRoot(const fs::path& projectInternalPath) {
    return projectInternalPath / "android-templates";
}

std::string verifyTemplate(const fs::path& dir) {
    std::string text;
    if (!templateReadText(dir / "template.json", text)) return "no template.json";
    nlohmann::json meta = nlohmann::json::parse(text, nullptr, false);
    if (!meta.is_object()) return "template.json does not parse";
    if (meta.value("format", 0) != TEMPLATE_FORMAT) return "template.json is of another format";
    if (!meta.contains("files") || !meta["files"].is_object() || meta["files"].empty()) return "template.json lists no files";
    for (auto it = meta["files"].begin(); it != meta["files"].end(); ++it) {
        const fs::path file = dir / FileUtils::pathFromUtf8(it.key());
        std::string hex, error;
        if (!sha256File(file, hex, &error)) return it.key() + " is missing";
        if (!it.value().is_object() || hex != it.value().value("sha256", "")) return it.key() + " is not the file template.json lists";
    }
    // and nothing was added beside them
    for (const std::string& file : templateFilesBelow(dir)) {
        if (file != "template.json" && !meta["files"].contains(file)) return file + " is not listed in template.json";
    }
    return "";
}

bool writeTemplateJson(const fs::path& dir, nlohmann::json meta, std::string& error) {
    nlohmann::json files = nlohmann::json::object();
    // (hidden files are listed too: verifyTemplate refuses what is not)
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const std::string relative = FileUtils::pathToGenericUtf8(it->path().lexically_relative(dir));
        if (relative == "template.json") continue;
        if (!relative.empty() && relative[0] == '.') {
            error = "the template holds a hidden file, " + relative;
            return false;
        }
        std::string hex;
        uint64_t size = 0;
        if (!sha256File(it->path(), hex, &error, &size)) return false;
        files[relative] = {{"sha256", hex}, {"size", size}};
    }
    meta["format"] = TEMPLATE_FORMAT;
    meta["files"] = files;
    return templateWrite(dir / "template.json", meta.dump(2) + "\n", error);
}

std::vector<fs::path> evictTemplates(const fs::path& root, size_t keep, const std::string& current) {
    struct Entry {
        fs::path dir;
        std::string created;
        fs::file_time_type time;
    };
    std::vector<Entry> templates;
    std::vector<fs::path> removed;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::string name = FileUtils::pathToUtf8(entry.path().filename());
        if (name.rfind(".staging-", 0) == 0) {
            // a build's staging folder: removed once its process is gone (another editor may be building)
            const std::string pid = name.substr(9);
            if (!pid.empty() && pid.find_first_not_of("0123456789") == std::string::npos && !io::isProcessRunning(std::stoll(pid))) {
                fs::remove_all(entry.path(), ec);
                removed.push_back(entry.path());
            }
            continue;
        }
        if (name.size() != 64 || name.find_first_not_of("0123456789abcdef") != std::string::npos || name == current) continue;
        std::string text, created;
        if (templateReadText(entry.path() / "template.json", text)) {
            const nlohmann::json meta = nlohmann::json::parse(text, nullptr, false);
            if (meta.is_object()) created = meta.value("created", "");
        }
        templates.push_back({entry.path(), created, fs::last_write_time(entry.path(), ec)});
    }
    std::sort(templates.begin(), templates.end(), [](const Entry& a, const Entry& b) {
        if (a.created != b.created) return a.created > b.created;
        return a.time > b.time;
    });
    // the current template is one of the kept ones
    const size_t others = current.empty() ? keep : (keep > 0 ? keep - 1 : 0);
    for (size_t i = others; i < templates.size(); i++) {
        fs::remove_all(templates[i].dir, ec);
        removed.push_back(templates[i].dir);
    }
    return removed;
}

bool installTemplate(const fs::path& staging, const fs::path& root, const std::string& fingerprint, std::string& error) {
    const fs::path target = root / fingerprint;
    std::error_code ec;
    if (fs::exists(target, ec)) {
        // a damaged template of this fingerprint: set aside, then removed once the new one is in place
        const fs::path old = root / (".staging-" + std::to_string(io::currentProcessId())) / ("old-" + fingerprint);
        fs::create_directories(old.parent_path(), ec);
        fs::remove_all(old, ec);
        if (!io::renameWithRetry(target, old, ec)) {
            error = "cannot replace " + target.string() + ": " + ec.message();
            return false;
        }
    }
    if (!io::renameWithRetry(staging, target, ec)) {
        error = "cannot move the template into " + target.string() + ": " + ec.message();
        return false;
    }
    return true;
}

std::map<std::string, std::string> movedSettings(const fs::path& root, const std::string& baseFingerprint) {
    std::string text;
    if (!templateReadText(root / "moved.json", text)) return {};
    const nlohmann::json moved = nlohmann::json::parse(text, nullptr, false);
    if (!moved.is_object() || !moved.contains(baseFingerprint) || !moved[baseFingerprint].is_object()) return {};
    std::map<std::string, std::string> settings;
    for (auto it = moved[baseFingerprint].begin(); it != moved[baseFingerprint].end(); ++it)
        if (it.value().is_string()) settings[it.key()] = it.value().get<std::string>();
    return settings;
}

bool recordMovedSettings(const fs::path& root, const std::string& baseFingerprint, const std::map<std::string, std::string>& settings,
                         std::string& error) {
    std::string text;
    nlohmann::json moved = nlohmann::json::object();
    if (templateReadText(root / "moved.json", text)) {
        moved = nlohmann::json::parse(text, nullptr, false);
        if (!moved.is_object()) moved = nlohmann::json::object();
    }
    std::map<std::string, std::string> all = movedSettings(root, baseFingerprint);
    for (const auto& [setting, rule] : settings) all[setting] = rule;
    moved[baseFingerprint] = all;
    return templateWrite(root / "moved.json", moved.dump(2) + "\n", error);
}

std::map<std::string, std::string> missingSentinels(const std::string& manifest, const std::vector<std::string>& expected) {
    std::map<std::string, std::string> missing;
    // the activity element of the player (its attributes, up to the first '>')
    const size_t activityName = manifest.find("\"com.jaspergameengine.jasperengine.MainActivity\"");
    const size_t activityStart = activityName == std::string::npos ? std::string::npos : manifest.rfind("<activity", activityName);
    const size_t activityEnd = activityStart == std::string::npos ? std::string::npos : manifest.find('>', activityName);
    const std::string activity = activityStart == std::string::npos || activityEnd == std::string::npos
                                     ? std::string() : manifest.substr(activityStart, activityEnd - activityStart);
    const size_t applicationStart = manifest.find("<application");
    const size_t applicationEnd = applicationStart == std::string::npos ? std::string::npos : manifest.find('>', applicationStart);
    const std::string application = applicationStart == std::string::npos || applicationEnd == std::string::npos
                                        ? std::string() : manifest.substr(applicationStart, applicationEnd - applicationStart);
    auto count = [](const std::string& text, const std::string& what) {
        size_t n = 0;
        for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) n++;
        return n;
    };
    // a rule that acted on the element, named for Build Settings
    auto rule = [](const std::string& element, const std::string& attribute) {
        for (const char* tool : {"tools:replace", "tools:remove", "tools:node"}) {
            const size_t at = element.find(tool);
            if (at == std::string::npos) continue;
            const size_t quote = element.find('"', at);
            const size_t end = quote == std::string::npos ? std::string::npos : element.find('"', quote + 1);
            const std::string value = end == std::string::npos ? "" : element.substr(quote + 1, end - quote - 1);
            if (std::string(tool) == "tools:node" || value.find(attribute) != std::string::npos)
                return std::string(tool) + "=\"" + value + "\"";
        }
        return std::string("an SDK's manifest");
    };
    for (const std::string& setting : expected) {
        if (setting == SETTING_LABEL) {
            const std::string attribute = std::string("android:label=\"") + SENTINEL_LABEL + "\"";
            if (application.find(attribute) == std::string::npos) missing[setting] = rule(application, "android:label") + " on <application>";
            else if (activity.find(attribute) == std::string::npos) missing[setting] = rule(activity, "android:label") + " on the player's activity";
        } else if (setting == SETTING_FULLSCREEN) {
            if (activity.find(std::string("android:theme=\"") + SENTINEL_THEME + "\"") == std::string::npos)
                missing[setting] = rule(activity, "android:theme") + " on the player's activity theme";
            else if (count(manifest, SENTINEL_FULLSCREEN) != 1) missing[setting] = "a rule on the jasperengine.fullscreen meta-data";
        } else if (setting == SETTING_KEEP_SCREEN_ON) {
            if (count(manifest, SENTINEL_KEEP_SCREEN_ON) != 1) missing[setting] = "a rule on the jasperengine.keepScreenOn meta-data";
        } else if (setting == SETTING_ORIENTATION) {
            // the repack writes the attribute: the merge must leave none on the activity
            if (activity.empty()) missing[setting] = "no player activity in the merged manifest";
            else if (activity.find("android:screenOrientation") != std::string::npos)
                missing[setting] = rule(activity, "android:screenOrientation") + " sets the player activity's screenOrientation";
        }
    }
    return missing;
}

// ---------------------------------------------------------------- R8

namespace {

    std::string templateGradleString(const std::string& value) {
        std::string out;
        for (char c : value) {
            if (c == '\\' || c == '"' || c == '$') out += '\\';
            out += c;
        }
        return out;
    }

    std::string templateXml(const std::string& value) {
        std::string out;
        for (char c : value) {
            switch (c) {
                case '&': out += "&amp;"; break;
                case '<': out += "&lt;"; break;
                case '>': out += "&gt;"; break;
                case '"': out += "&quot;"; break;
                case '\'': out += "&apos;"; break;
                default: out += c;
            }
        }
        return out;
    }

    // the lines of an XML fragment, each indented (blank ones dropped)
    std::string templateFragment(std::string xml, const char* indent) {
        xml.erase(std::remove(xml.begin(), xml.end(), '\r'), xml.end());
        std::string out;
        size_t start = 0;
        while (start < xml.size()) {
            const size_t end = std::min(xml.find('\n', start), xml.size());
            const std::string line = xml.substr(start, end - start);
            if (line.find_first_not_of(" \t") != std::string::npos) out += indent + line + "\n";
            start = end + 1;
        }
        return out;
    }

    // Removes the block that starts with `head` (through its matching brace); false when it is not there
    bool templateRemoveBlock(std::string& text, const std::string& head) {
        const size_t start = text.find(head);
        if (start == std::string::npos) return false;
        size_t at = text.find('{', start);
        if (at == std::string::npos) return false;
        int depth = 0;
        for (; at < text.size(); at++) {
            if (text[at] == '{') depth++;
            else if (text[at] == '}' && --depth == 0) break;
        }
        if (at >= text.size()) return false;
        size_t end = at + 1;
        if (end < text.size() && text[end] == '\n') end++;
        text.erase(start, end - start);
        return true;
    }

    bool templateCopyTree(const fs::path& from, const fs::path& to, std::string& error) {
        std::error_code ec;
        fs::create_directories(to, ec);
        for (auto it = fs::recursive_directory_iterator(from, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            const std::string name = FileUtils::pathToUtf8(it->path().filename());
            const bool directory = it->is_directory(ec);
            // a Gradle run's own files in the editor's copy are not the template's
            if (directory && (name == "build" || name == ".gradle" || name == ".cxx" || name == ".idea")) {
                it.disable_recursion_pending();
                continue;
            }
            const fs::path target = to / it->path().lexically_relative(from);
            if (directory) fs::create_directories(target, ec);
            else if (name != "local.properties") fs::copy_file(it->path(), target, ec);
            if (ec) break;
        }
        if (ec) {
            error = "cannot copy " + from.string() + " into the Android template build: " + ec.message();
            return false;
        }
        return true;
    }

    // The manifest the template's app module is built with: the prebuilt player's (AndroidManifest.template.xml), in
    // the form AGP reads (no package, version or uses-sdk: the Gradle files set them), the template-rebuild values
    // written in, the repack-applied ones as sentinels (a full build: their values)
    bool templateSourceManifest(const GradleBuild& build, const std::string& templateText, std::string& manifest, std::string& error) {
        const Inputs& inputs = build.inputs;
        const AndroidProjectSettings& s = inputs.settings;
        manifest = templateText;
        for (const char* marker : {"{{PERMISSIONS}}", "{{ALLOW_BACKUP}}", "{{ICON}}", "{{LABEL}}", "{{THEME}}", "{{ORIENTATION}}", "{{FULLSCREEN}}",
                                   "{{KEEP_SCREEN_ON}}", "{{TEXTURE_SUPPORT}}", "{{NATIVE_MANIFEST_XML}}", "{{NATIVE_APPLICATION_XML}}"}) {
            if (manifest.find(marker) == std::string::npos) {
                error = std::string("the player's AndroidManifest.template.xml has no ") + marker;
                return false;
            }
        }
        manifest = std::regex_replace(manifest, std::regex("\\s+package=\"[^\"]*\""), "");
        manifest = std::regex_replace(manifest, std::regex("\\s+android:versionCode=\"[^\"]*\""), "");
        manifest = std::regex_replace(manifest, std::regex("\\s+android:versionName=\"[^\"]*\""), "");
        manifest = std::regex_replace(manifest, std::regex("\\n[ \\t]*<uses-sdk[^>]*/>"), "");
        // AGP decides how the libraries are packaged (by minSdk), and says so in the packaged manifest
        manifest = std::regex_replace(manifest, std::regex("\\s+android:extractNativeLibs=\"[^\"]*\""), "");
        const std::pair<const char*, const std::string*> fragments[] = {{"android.manifest_xml", &s.manifestXml},
                                                                        {"android.manifest_application_xml", &s.manifestApplicationXml}};
        bool tools = false;
        for (const auto& [setting, xml] : fragments) {
            const std::string why = NativePlugins::xmlFragmentError(*xml);
            if (!why.empty()) {
                error = std::string("Project Settings > Native Plugins > Android (") + setting + ") is " + why;
                return false;
            }
            tools = tools || xml->find("tools:") != std::string::npos;
        }
        if (tools) {
            templateReplaceAll(manifest, "xmlns:android=\"http://schemas.android.com/apk/res/android\"",
                               "xmlns:android=\"http://schemas.android.com/apk/res/android\"\n    xmlns:tools=\"http://schemas.android.com/tools\"");
        }
        std::string permissions;
        std::set<std::string> written;
        for (const std::string& permission : templateNonEmpty(inputs.permissions)) {
            if (!written.insert(permission).second) continue;
            if (permission.find_first_of("\"<>&") != std::string::npos) {
                error = "\"" + permission + "\" is not a permission name (android.extra_permissions)";
                return false;
            }
            permissions += "    <uses-permission android:name=\"" + permission + "\" />\n";
        }
        auto value = [&](const char* setting, const std::string& sentinel, const std::string& actual) {
            return build.full || inputs.moved.count(setting) ? actual : sentinel;
        };
        bool unsupported = false;
        const PresentationSettings& presentation = build.presentation;
        const std::string orientation = PlatformRules::androidManifestOrientation(
            PlatformRules::androidRequestedOrientation(presentation.defaultOrientation, presentation.effectiveAllowedOrientations(), &unsupported));
        const bool writeOrientation = (build.full || inputs.moved.count(SETTING_ORIENTATION)) && !orientation.empty();
        templateReplaceAll(manifest, "{{PERMISSIONS}}", permissions);
        templateReplaceAll(manifest, "{{ALLOW_BACKUP}}", s.allowBackup ? "true" : "false");
        templateReplaceAll(manifest, "{{BACKUP_RULES}}", androidBackupRulesAttributes(s.allowBackup, s.targetSdk));
        templateReplaceAll(manifest, "{{ICON}}", std::string("@mipmap/") + ICON_NAME + "\"\n        android:roundIcon=\"@mipmap/" + ICON_NAME + "_round");
        templateReplaceAll(manifest, "{{LABEL}}", value(SETTING_LABEL, SENTINEL_LABEL, templateXml(build.label)));
        templateReplaceAll(manifest, "{{THEME}}", value(SETTING_FULLSCREEN, SENTINEL_THEME, s.fullscreen ? "@style/AppTheme" : "@style/AppThemeWindowed"));
        templateReplaceAll(manifest, "{{FULLSCREEN}}", value(SETTING_FULLSCREEN, SENTINEL_FULLSCREEN, s.fullscreen ? "true" : "false"));
        templateReplaceAll(manifest, "{{KEEP_SCREEN_ON}}", value(SETTING_KEEP_SCREEN_ON, SENTINEL_KEEP_SCREEN_ON, presentation.keepScreenOn ? "true" : "false"));
        // written in: an input of the template (rarely changed; no sentinel)
        templateReplaceAll(manifest, "{{END_PROCESS_ON_QUIT}}", s.endProcessOnQuit ? "true" : "false");
        templateReplaceAll(manifest, "{{ORIENTATION}}", writeOrientation ? "\n            android:screenOrientation=\"" + orientation + "\"" : "");
        templateReplaceAll(manifest, "{{TEXTURE_SUPPORT}}", inputs.astc ? "    <supports-gl-texture android:name=\"GL_KHR_texture_compression_astc_ldr\" />\n" : "");
        templateReplaceAll(manifest, "{{NATIVE_MANIFEST_XML}}", templateFragment(s.manifestXml, "    "));
        templateReplaceAll(manifest, "{{NATIVE_APPLICATION_XML}}", templateFragment(s.manifestApplicationXml, "        "));
        // AGP makes a debug variant debuggable itself
        templateReplaceAll(manifest, "{{DEBUGGABLE}}", "");
        // plain http:// as the export's Gradle project declares it (writeGradleProject writes the file)
        const size_t application = manifest.find("<application");
        if (application != std::string::npos)
            manifest.insert(application + std::string("<application").size(),
                            std::string("\n        android:networkSecurityConfig=\"@xml/") + kAndroidNetworkSecurityConfig + "\"");
        return true;
    }

}

bool writeGradleProject(const GradleBuild& build, std::string& error) {
    const Inputs& inputs = build.inputs;
    const AndroidProjectSettings& s = inputs.settings;
    const fs::path root = build.workDir / "gradle";
    const fs::path workspace = root / "workspaces" / "androidstudio";
    const fs::path app = workspace / "app";
    std::error_code ec;
    fs::remove_all(root, ec);
    if (!templateCopyTree(build.engineDir / "workspaces" / "androidstudio", workspace, error)) return false;
    for (const char* part : {"java", "java-bridge", "player"}) {
        if (!templateCopyTree(build.engineDir / "platform" / "android" / part, root / "platform" / "android" / part, error)) return false;
    }
    // the daemon JVM criteria would provision another JDK: the template uses the pinned one (S103 R1, D4)
    fs::remove(workspace / "gradle" / "gradle-daemon-jvm.properties", ec);
    // the plugins' Android files, as the export copies them (NativeExportAndroid reads project/plugins/native)
    const fs::path pluginsSource = inputs.projectPath / NativePlugins::relativeRoot();
    const fs::path pluginsTarget = root / "project" / NativePlugins::relativeRoot();
    if (fs::is_directory(pluginsSource / "android", ec) && !templateCopyTree(pluginsSource / "android", pluginsTarget / "android", error)) return false;
    // and every plugin folder's (its Gradle module, or only a Gradle plugin config file)
    for (const auto& entry : fs::directory_iterator(pluginsSource, ec)) {
        const fs::path android = entry.path() / "android";
        if (entry.path().filename() == "android" || !fs::is_directory(android, ec)) continue;
        if (!templateCopyTree(android, pluginsTarget / entry.path().filename() / "android", error)) return false;
    }
    ec.clear();

    std::string gradle;
    if (!templateReadText(app / "build.gradle", gradle)) {
        error = "the editor's Android Gradle project has no app/build.gradle (" + app.string() + ")";
        return false;
    }
    gradle.erase(std::remove(gradle.begin(), gradle.end(), '\r'), gradle.end());
    for (const char* marker : {"compileSdk 36", "applicationId \"com.yourcompany.project\"", "minSdkVersion 24", "targetSdkVersion 36", "versionCode 1",
                               "versionName \"1.0\"", androidnative::GRADLE_DEBUG_SYMBOL_LEVEL_LINE}) {
        if (gradle.find(marker) == std::string::npos) {
            error = std::string("Incompatible Android Gradle template: app/build.gradle has no ") + marker;
            return false;
        }
    }
    templateReplaceAll(gradle, "compileSdk 36", "compileSdk " + std::to_string(s.targetSdk));
    templateReplaceAll(gradle, "applicationId \"com.yourcompany.project\"", "applicationId \"" + templateGradleString(inputs.applicationId) + "\"");
    templateReplaceAll(gradle, "minSdkVersion 24", "minSdkVersion " + std::to_string(s.minSdk));
    templateReplaceAll(gradle, "targetSdkVersion 36", "targetSdkVersion " + std::to_string(s.targetSdk));
    // the native debug metadata the release bundle carries (the SDKs' libraries' in a template, every library's in a full build)
    templateReplaceAll(gradle, androidnative::GRADLE_DEBUG_SYMBOL_LEVEL_LINE, androidnative::gradleDebugSymbolLevelLine(s.debugSymbols));
    // the version is a repack-applied value (aapt2 link --version-code/--version-name); a full build sets the build's
    templateReplaceAll(gradle, "versionCode 1", "versionCode " + std::to_string(build.full ? build.versionCode : 1u));
    templateReplaceAll(gradle, "versionName \"1.0\"", "versionName \"" + templateGradleString(build.full ? build.versionName : "1.0") + "\"");
    // the engine's libraries come in as jniLibs (jasper-template.gradle): no native build
    if (!templateRemoveBlock(gradle, "    externalNativeBuild {\n        cmake {\n            path")) {
        error = "Incompatible Android Gradle template: app/build.gradle has no externalNativeBuild.cmake.path block";
        return false;
    }
    NativeExportAndroid::Result nativeExport;
    NativeExportAndroid::PluginFolders folders;
    folders.modules = inputs.pluginModules;
    folders.configFiles = inputs.configFiles;
    if (!NativeExportAndroid::write(workspace, root / "project", s, gradle, nativeExport, error, folders)) return false;
    {
        std::string script;
        if (!templateReadText(build.engineDir / "platform" / "android" / "template" / "jasper-template.gradle", script)) {
            error = "the editor has no engine/platform/android/template/jasper-template.gradle";
            return false;
        }
        // written into the app module's script, not applied from a file of its own: an applied script does not see the
        // Android Gradle plugin's classes, which its imports name (they go to the top)
        std::string imports, body;
        size_t start = 0;
        script.erase(std::remove(script.begin(), script.end(), '\r'), script.end());
        while (start < script.size()) {
            const size_t end = std::min(script.find('\n', start), script.size());
            const std::string line = script.substr(start, end - start) + "\n";
            (line.rfind("import ", 0) == 0 ? imports : body) += line;
            start = end + 1;
        }
        gradle = imports + gradle + "\n// ---- the Android template build (S103 R8): engine/platform/android/template/jasper-template.gradle\n" + body;
    }
    if (!templateWrite(app / "build.gradle", gradle, error)) return false;

    // the manifest
    std::string templateText, manifest;
    if (!templateReadText(root / "platform" / "android" / "player" / "AndroidManifest.template.xml", templateText)) {
        error = "the editor has no engine/platform/android/player/AndroidManifest.template.xml";
        return false;
    }
    if (!templateSourceManifest(build, templateText, manifest, error)) return false;
    if (!templateWrite(app / "src" / "main" / "AndroidManifest.xml", manifest, error)) return false;

    // jasper-template-res: the sentinel theme, and the launcher icons a template always names (the project's in a
    // full build, placeholders, copies of the default icon, for the others)
    const fs::path res = app / "jasper-template-res";
    if (!templateWrite(res / "values" / "jasper-template.xml",
                       "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                       "<!-- the theme sentinel of an Android template (S103 R10): the repack writes the build's theme there -->\n"
                       "<resources>\n    <style name=\"JasperSentinelTheme\" parent=\"Theme.AppCompat.Light.NoActionBar\" />\n</resources>\n",
                       error))
        return false;
    if (!templateWrite(res / "xml" / (std::string(kAndroidNetworkSecurityConfig) + ".xml"),
                       Exporter::androidNetworkSecurityConfig(inputs.allowInsecureHttp), error))
        return false;
    std::set<std::string> provided;
    if (build.full) {
        AndroidIcons icons;
        if (!writeAndroidLauncherIcons(s, inputs.projectPath, res, ICON_NAME, icons, error)) return false;
        for (const std::string& file : icons.files) {
            const std::string name = fs::path(file).stem().string();
            provided.insert(name);
        }
    }
    for (const AndroidIconDensity& density : androidIconDensities()) {
        const fs::path source = app / "src" / "main" / "res" / density.folder / "ic_launcher.png";
        for (const std::string& name : iconResourceNames()) {
            if (provided.count(name)) continue;
            fs::create_directories(res / density.folder, ec);
            fs::copy_file(source, res / density.folder / (name + ".png"), ec);
            if (ec) {
                error = "cannot write the template's placeholder icon " + name + ": " + ec.message();
                return false;
            }
        }
    }

    // the asset pack: a placeholder (a pack may not be empty), or a full bundle's content (at the assets root, which an
    // Android Compile build's library reads)
    const fs::path packAssets = workspace / "game_content" / "src" / "main" / "assets";
    fs::remove_all(packAssets, ec);
    if (build.full && build.format == "aab") {
        if (!templateCopyTree(build.contentDir, packAssets, error)) return false;
    } else if (!templateWrite(packAssets / "jasper-template-placeholder.txt", "the game's content goes here (S103 R11)\n", error)) {
        return false;
    }
    // where the SDK is (AGP reads ANDROID_HOME too)
    return templateWrite(workspace / "local.properties", "sdk.dir=" + templateGradleString(FileUtils::pathToGenericUtf8(build.tools.sdk)) + "\n", error);
}

std::string gradleDiagnostic(const std::string& rawLine) {
    std::string line = rawLine;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    static const std::regex kotlin(R"(^[ew]: (file://)?(/?[^ ]+\.(kt|kts|java)):(\d+):(\d+)? ?(.*)$)");
    static const std::regex javac(R"(^(.+\.java):(\d+): (error|warning): (.*)$)");
    static const std::regex merger(R"(^(.+\.xml):(\d+)(:\d+(-\d+:?\d*)?)? Error:?\s*(.*)$)");
    static const std::regex aapt(R"(^.*?(ERROR|error):\s*(.+\.xml):(\d+):\s*(.*)$)");
    static const std::regex resolve(R"(^\s*(> )?Could not (find|resolve) ([^ ]+:[^ ]+(:[^ ]+)?)\.?(.*)$)");
    static const std::regex searched(R"(^\s*(- |\s)(https?://\S+))");
    std::smatch m;
    if (std::regex_match(line, m, kotlin) && line[0] == 'e') return m[2].str() + ":" + m[4].str() + ": error: " + m[6].str();
    if (std::regex_match(line, m, javac) && m[3] == "error") return m[1].str() + ":" + m[2].str() + ": error: " + m[4].str();
    if (std::regex_match(line, m, merger)) return m[1].str() + ":" + m[2].str() + ": error: " + m[5].str();
    if (std::regex_match(line, m, aapt)) return m[2].str() + ":" + m[3].str() + ": error: " + m[4].str();
    if (std::regex_match(line, m, resolve)) {
        std::string coordinate = m[3].str();
        while (!coordinate.empty() && coordinate.back() == '.') coordinate.pop_back();
        return "cannot resolve " + coordinate;
    }
    if (std::regex_search(line, m, searched) && (line.find(".pom") != std::string::npos || line.find(".jar") != std::string::npos ||
                                                 line.find(".aar") != std::string::npos || line.find("maven-metadata") != std::string::npos))
        return "  searched " + m[2].str();
    return "";
}

std::string gradleMemoryFailure(const std::string& line) {
    const auto has = [&line](const char* text) { return line.find(text) != std::string::npos; };
    if (has("OutOfMemoryError: Metaspace")) return "metaspace";
    // the Kotlin compile daemon's own heap (kotlin.daemon.jvmargs), before the generic OutOfMemoryError below
    if (has("Not enough memory to run compilation") || (has("OutOfMemoryError") && has("Kotlin"))) return "kotlin";
    if (has("OutOfMemoryError") || has("GC overhead limit exceeded") || has("JVM heap space is exhausted") ||
        has("garbage collector is thrashing") || has("running out of JVM memory"))
        return "heap";
    if (has("Gradle build daemon disappeared unexpectedly") || has("daemon has terminated unexpectedly")) return "killed";
    return "";
}

std::string gradleMemoryAdvice(const std::string& cause, const std::string& jvmArgs, int systemMiB) {
    const std::string where = "Project Settings > Native Plugins > Android > Gradle Properties (android.gradle_properties)";
    const std::string used = jvmArgs.empty() ? std::string() : " with org.gradle.jvmargs=" + jvmArgs;
    const std::string machine = systemMiB > 0 ? "this machine has " + std::to_string(systemMiB) + " MiB of memory in all" : "";
    // the heap the build had (-Xmx, MiB; 0 when its arguments name none)
    int heapMiB = 0;
    std::smatch m;
    if (std::regex_search(jvmArgs, m, std::regex(R"(-Xmx([0-9]+)([kKmMgG]?))"))) {
        const long long value = std::stoll(m[1].str());
        const char unit = m[2].str().empty() ? 'b' : static_cast<char>(std::tolower(static_cast<unsigned char>(m[2].str()[0])));
        heapMiB = static_cast<int>(unit == 'g' ? value * 1024 : unit == 'm' ? value : unit == 'k' ? value / 1024 : value / (1024 * 1024));
    }
    if (cause == "metaspace") {
        return "the Gradle build ran out of class metadata space (Metaspace)" + used + ": add -XX:MaxMetaspaceSize=1g to org.gradle.jvmargs in " +
               where + ", e.g. org.gradle.jvmargs=" + (jvmArgs.empty() ? std::string("-Xmx4096m") : jvmArgs) + " -XX:MaxMetaspaceSize=1g";
    }
    if (cause == "kotlin") {
        return "the Kotlin compiler ran out of memory: give its daemon a heap of its own in " + where +
               ", e.g. kotlin.daemon.jvmargs=-Xmx2048m" + (machine.empty() ? std::string() : " (" + machine + ")");
    }
    if (cause == "killed") {
        return "the Gradle build daemon disappeared" + used + "; the system stops it when memory runs out" +
               (machine.empty() ? std::string() : " (" + machine + ")") + ": lower the heap or the parallel workers in " + where +
               ", e.g. org.gradle.workers.max=2, or close other programs";
    }
    // twice the heap the build had, at least 4 GiB, in whole GiB, and at most half of the machine
    int suggested = std::max(heapMiB * 2, 4096);
    suggested = (suggested + 1023) / 1024 * 1024;
    if (systemMiB > 0) suggested = std::min(suggested, systemMiB / 2 / 1024 * 1024);
    std::string advice = "the Gradle build ran out of heap memory" + used + ": ";
    if (suggested > heapMiB) {
        advice += "raise it in " + where + ", e.g. org.gradle.jvmargs=-Xmx" + std::to_string(suggested) + "m -Dfile.encoding=UTF-8, within what this machine has free" +
                  (machine.empty() ? std::string() : " (" + machine + ")") + "; fewer parallel workers (org.gradle.workers.max=2) need less of it";
    } else {
        advice += (machine.empty() ? std::string("this machine") : machine) + ", too little for a larger heap: lower the parallel workers in " + where +
                  ", e.g. org.gradle.workers.max=2, or close other programs";
    }
    return advice;
}

GradleMemory gradleMemoryFor(int physicalMiB, unsigned cores) {
    GradleMemory memory;
    if (physicalMiB <= 0) {
        memory.jvmArgs = "-Xmx4g -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8";
        memory.kotlinJvmArgs = "-Xmx2048m";
        return memory;
    }
    const int heap = std::clamp(physicalMiB / 4 / 256 * 256, 2048, 8192);
    memory.jvmArgs = "-Xmx" + std::to_string(heap) + "m -XX:MaxMetaspaceSize=1g -Dfile.encoding=UTF-8";
    memory.kotlinJvmArgs = "-Xmx" + std::to_string(std::min(2048, heap / 2)) + "m";
    // about 1 GiB of heap per worker: ONE measurement (a game port's ads and purchases SDKs, Release with R8: 6 workers
    // peaked at 5,349 MiB of heap), not a rule
    unsigned workers = std::max(2u, static_cast<unsigned>(heap / 1024));
    if (cores > 0) workers = std::min(workers, std::max(2u, cores));
    memory.workersMax = workers;
    return memory;
}

std::vector<std::string> gradleMemoryLines(const GradleMemory& memory, const std::vector<std::string>& projectLines) {
    std::set<std::string> projectKeys;
    for (const std::string& line : projectLines) {
        const size_t separator = line.find('=');
        if (separator == std::string::npos) continue;
        std::string key = line.substr(0, separator);
        key.erase(0, key.find_first_not_of(" \t"));
        key.erase(key.find_last_not_of(" \t") + 1);
        projectKeys.insert(key);
    }
    std::vector<std::string> lines;
    if (projectKeys.count("org.gradle.jvmargs")) return lines;
    lines.push_back("org.gradle.jvmargs=" + memory.jvmArgs);
    if (!projectKeys.count("kotlin.daemon.jvmargs")) lines.push_back("kotlin.daemon.jvmargs=" + memory.kotlinJvmArgs);
    if (memory.workersMax > 0 && !projectKeys.count("org.gradle.workers.max"))
        lines.push_back("org.gradle.workers.max=" + std::to_string(memory.workersMax));
    return lines;
}

namespace {

    // org.gradle.jvmargs of a gradle.properties text ("" when it has none)
    std::string gradlePropertiesJvmArgs(const fs::path& file) {
        std::string text, value;
        if (!templateReadText(file, text)) return value;
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            const size_t start = line.find_first_not_of(" \t");
            if (start == std::string::npos || line.compare(start, 18, "org.gradle.jvmargs") != 0) continue;
            const size_t separator = line.find_first_of("=:", start + 18);
            if (separator == std::string::npos) continue;
            value = line.substr(separator + 1);
            value.erase(0, value.find_first_not_of(" \t"));
        }
        return value;
    }

}

bool runGradle(const GradleBuild& build, CommandRunner& runner, const std::function<void(const std::string&)>& onLine, std::string& error) {
    const fs::path workspace = build.workDir / "gradle" / "workspaces" / "androidstudio";
    const fs::path java = build.tools.jdk / "bin" /
#ifdef _WIN32
                          "java.exe";
#else
                          "java";
#endif
    std::error_code ec;
    if (!fs::is_regular_file(java, ec)) {
        error = "the JDK for the Android template build is missing (" + java.string() + "): jasperengine-editor toolchains install android-template";
        return false;
    }
    // this machine's memory for the build, where the project's own lines leave it (after the fingerprint)
    {
        const fs::path properties = workspace / "gradle.properties";
        std::string text;
        templateReadText(properties, text);
        const std::vector<std::string> lines =
            gradleMemoryLines(gradleMemoryFor(HostServices::systemMemoryMiB(), std::thread::hardware_concurrency()), build.inputs.settings.gradleProperties);
        if (!lines.empty() && !templateWrite(properties, NativeExportAndroid::withGradleProperties(text, lines), error)) return false;
    }
    const std::string variant = build.inputs.development ? "Debug" : "Release";
    // Gradle 9.6.0 from GRADLE_USER_HOME/wrapper/dists, where the editor installs it (S103 R1): its own launcher once
    // the wrapper has unpacked it (POSIX), else the wrapper's main class, as gradlew runs it (which unpacks it, checked
    // against distributionSha256Sum). No daemon outlives the build
    std::vector<std::string> args;
#ifndef _WIN32
    if (!build.inputs.tools.gradle.empty()) {
        const std::string version = build.inputs.tools.gradle;
        for (const auto& dist : fs::directory_iterator(build.tools.gradleUserHome / "wrapper" / "dists", ec)) {
            if (dist.path().filename().string().rfind("gradle-" + version + "-", 0) != 0) continue;
            for (const auto& hash : fs::directory_iterator(dist.path(), ec)) {
                const fs::path launcher = hash.path() / ("gradle-" + version) / "bin" / "gradle";
                if (fs::is_regular_file(launcher, ec)) args = {launcher.string()};
            }
        }
        ec.clear();
    }
#endif
    if (args.empty())
        args = {java.string(), "-Xmx64m", "-Xms64m", "-Dorg.gradle.appname=gradlew", "-classpath",
                (workspace / "gradle" / "wrapper" / "gradle-wrapper.jar").string(), "org.gradle.wrapper.GradleWrapperMain"};
    for (const std::string& argument : {std::string("--no-daemon"), std::string("--console=plain"), std::string("-PjasperPlayer=true"),
                                        "-PjasperTemplateLibs=" + build.libsDir.string(), std::string("-Dorg.gradle.java.installations.auto-download=false")})
        args.push_back(argument);
    if (build.full) {
        args.push_back("-PjasperTemplateFormat=" + build.format);
        args.push_back("-PjasperTemplateContent=" + build.contentDir.string());
        std::string abis;
        for (const std::string& abi : build.abis) abis += (abis.empty() ? "" : ",") + abi;
        args.push_back("-PjasperTemplateAbis=" + abis);
        args.push_back((build.format == "aab" ? "bundle" : "assemble") + variant);
    } else {
        args.push_back("-PjasperTemplateOut=" + build.templateOut.string());
        args.push_back("jasperTemplate" + variant);
    }

    CommandRunner::Environment env = CommandRunner::currentEnvironment();
    CommandRunner::setVariable(env, "JAVA_HOME", build.tools.jdk.string());
    CommandRunner::setVariable(env, "ANDROID_HOME", build.tools.sdk.string());
    CommandRunner::setVariable(env, "ANDROID_SDK_ROOT", build.tools.sdk.string());
    CommandRunner::setVariable(env, "GRADLE_USER_HOME", build.tools.gradleUserHome.string());
#ifdef _WIN32
    const char separator = ';';
#else
    const char separator = ':';
#endif
    const std::string path = CommandRunner::variable(env, "PATH");
    CommandRunner::setVariable(env, "PATH", (build.tools.jdk / "bin").string() + (path.empty() ? "" : std::string(1, separator) + path));
    // (GRADLE_OPTS passes on: a proxy's settings reach Gradle that way)

    std::vector<std::string> diagnostics, wentWrong;
    std::string tail, memory;
    bool inWentWrong = false;
    const bool ok = runner.run(args, workspace, [&](const std::string& line) {
        if (onLine) onLine(line);
        // the first cause found, a heap one before a disappeared daemon (which follows it)
        const std::string cause = gradleMemoryFailure(line);
        if (!cause.empty() && (memory.empty() || memory == "killed")) memory = cause;
        const std::string diagnostic = gradleDiagnostic(line);
        if (!diagnostic.empty() && diagnostics.size() < 40 && std::find(diagnostics.begin(), diagnostics.end(), diagnostic) == diagnostics.end())
            diagnostics.push_back(diagnostic);
        if (line.rfind("* What went wrong:", 0) == 0) inWentWrong = true;
        else if (inWentWrong && (line.rfind("* Try:", 0) == 0 || line.rfind("* Exception is:", 0) == 0)) inWentWrong = false;
        else if (inWentWrong && wentWrong.size() < 30 && line.find_first_not_of(" \t") != std::string::npos) wentWrong.push_back(line);
        tail += line + "\n";
        if (tail.size() > 3000) tail.erase(0, tail.size() - 3000);
    }, &env);
    if (ok) return true;
    if (runner.isCancelRequested()) {
        error = "Build cancelled";
        return false;
    }
    error = std::string("the Android ") + (build.full ? "Gradle build" : "template build") + " failed (Gradle):";
    if (!memory.empty()) {
        // the heap the build had: GRADLE_USER_HOME's gradle.properties wins over the project's (Gradle's order)
        std::string jvmArgs = gradlePropertiesJvmArgs(build.tools.gradleUserHome / "gradle.properties");
        if (jvmArgs.empty()) jvmArgs = gradlePropertiesJvmArgs(workspace / "gradle.properties");
        error += " " + gradleMemoryAdvice(memory, jvmArgs, HostServices::systemMemoryMiB());
    }
    for (const std::string& diagnostic : diagnostics) error += "\n" + diagnostic;
    if (!wentWrong.empty()) {
        error += "\nWhat went wrong:";
        for (const std::string& line : wentWrong) error += "\n" + line;
    }
    if (diagnostics.empty() && wentWrong.empty()) error += "\n" + tail;
    return false;
}

fs::path fullBuildOutput(const GradleBuild& build) {
    const std::string variant = build.inputs.development ? "debug" : "release";
    const fs::path dir = build.workDir / "gradle" / "workspaces" / "androidstudio" / "app" / "build" / "outputs" /
                         (build.format == "aab" ? "bundle" : "apk") / variant;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string ext = entry.path().extension().string();
        if (ext == (build.format == "aab" ? ".aab" : ".apk")) return entry.path();
    }
    return {};
}


// ---------------------------------------------------------------- the template a build uses

nlohmann::json newestTemplateDeps(const fs::path& root, std::string* fingerprint) {
    std::string newest, newestCreated;
    nlohmann::json deps;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        const std::string name = FileUtils::pathToUtf8(entry.path().filename());
        if (name.size() != 64 || name.find_first_not_of("0123456789abcdef") != std::string::npos) continue;
        std::string text;
        if (!templateReadText(entry.path() / "template.json", text)) continue;
        const nlohmann::json meta = nlohmann::json::parse(text, nullptr, false);
        if (!meta.is_object() || !meta.contains("deps")) continue;
        const std::string created = meta.value("created", "");
        if (newest.empty() || created > newestCreated) {
            newest = name;
            newestCreated = created;
            deps = meta["deps"];
        }
    }
    if (fingerprint) *fingerprint = newest;
    return deps;
}

namespace {

    std::string templateNow() {
        const auto now = std::chrono::system_clock::now();
        const std::time_t t = std::chrono::system_clock::to_time_t(now);
        std::tm utc{};
#ifdef _WIN32
        gmtime_s(&utc, &t);
#else
        gmtime_r(&t, &utc);
#endif
        char text[32];
        std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
        char withMs[40];
        std::snprintf(withMs, sizeof(withMs), "%.19s.%03dZ", text, static_cast<int>(ms));
        return withMs;
    }

    // The bundle's config as bundletool's JSON (build-bundle --config reads it back): from the template build's bundle
    bool templateBundleConfig(const fs::path& java, const fs::path& bundletool, const fs::path& bundle, std::string& json, std::string& error) {
        std::string output;
        const int code = CommandRunner::captureResult({java.string(), "-jar", bundletool.string(), "dump", "config", "--bundle=" + bundle.string()},
                                                      output, 120000);
        if (code != 0) {
            error = "bundletool dump config failed on the template's bundle (exit " + std::to_string(code) + "):\n" + output;
            return false;
        }
        // its output is the JSON alone
        const size_t start = output.find('{');
        const size_t end = output.rfind('}');
        if (start == std::string::npos || end == std::string::npos || end < start) {
            error = "bundletool dump config printed no JSON:\n" + output;
            return false;
        }
        json = output.substr(start, end - start + 1) + "\n";
        return nlohmann::json::accept(json) || (error = "bundletool dump config printed text that is not JSON", false);
    }

}

bool ensureTemplate(const EnsureRequest& request, CommandRunner& runner, const std::function<void(const std::string&)>& onLine,
                    EnsureResult& result, std::string& error) {
    result = EnsureResult();
    std::error_code ec;
    fs::create_directories(request.root, ec);
    GradleBuild build = request.build;
    build.full = false;
    build.inputs.moved.clear();
    nlohmann::json base;
    if (!depsDocument(build.inputs, base, error)) return false;
    const std::string baseFingerprint = fingerprintOf(base);
    const std::vector<std::string> baseExpected = {SETTING_LABEL, SETTING_FULLSCREEN, SETTING_KEEP_SCREEN_ON, SETTING_ORIENTATION};
    std::string previous;
    const nlohmann::json previousDeps = newestTemplateDeps(request.root, &previous);

    // a sentinel that moves makes a second template build with the setting written in (R10); never more
    for (int attempt = 0; attempt < 2; attempt++) {
        build.inputs.moved.clear();
        std::vector<std::string> expected;
        const std::map<std::string, std::string> moved = movedSettings(request.root, baseFingerprint);
        for (const std::string& setting : baseExpected) {
            if (moved.count(setting))
                build.inputs.moved[setting] = request.movedValue ? request.movedValue(setting) : "";
            else
                expected.push_back(setting);
        }
        nlohmann::json deps;
        if (!depsDocument(build.inputs, deps, error)) return false;
        result.deps = deps;
        result.fingerprint = fingerprintOf(deps);
        result.dir = request.root / result.fingerprint;
        if (!previousDeps.is_null() && previous != result.fingerprint) result.changed = changedInputs(previousDeps, deps);

        const bool exists = fs::is_directory(result.dir, ec);
        const std::string damage = exists ? verifyTemplate(result.dir) : "";
        if (exists && damage.empty() && !request.rebuild) {
            // the newest one again (eviction keeps the ones in use)
            fs::last_write_time(result.dir, fs::file_time_type::clock::now(), ec);
            evictTemplates(request.root, KEEP_TEMPLATES, result.fingerprint);
            return true;
        }
        result.rebuildReason = request.rebuild ? "Rebuild Android Template"
                               : exists        ? "the cached template is damaged (" + damage + ")"
                               : previous.empty() ? "no Android template yet"
                                                  : "the Android SDK inputs changed";

        const fs::path staging = request.root / (".staging-" + std::to_string(io::currentProcessId()));
        struct StagingCleanup {
            fs::path dir;
            ~StagingCleanup() {
                std::error_code ignored;
                fs::remove_all(dir, ignored);
            }
        } cleanup{staging};
        fs::remove_all(staging, ec);
        fs::create_directories(staging, ec);
        build.workDir = staging;
        build.templateOut = staging / "template";
        Out::info("Android: building the Android template %s (%s)", result.fingerprint.substr(0, 12).c_str(), result.rebuildReason.c_str());
        if (!writeGradleProject(build, error)) return false;
        const auto started = std::chrono::steady_clock::now();
        if (!runGradle(build, runner, onLine, error)) return false;
        result.gradleSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

        std::string merged;
        if (!templateReadText(build.templateOut / "manifest" / "AndroidManifest.xml", merged)) {
            error = "the Android template build collected no merged manifest";
            return false;
        }
        const std::map<std::string, std::string> missing = missingSentinels(merged, expected);
        if (!missing.empty()) {
            for (const auto& [setting, rule] : missing) {
                result.moved[setting] = rule;
                Out::warning("Android: %s, which moves the %s setting into this project's Android template (S103 R10): changing it rebuilds the template",
                             rule.c_str(), setting.c_str());
            }
            if (attempt == 1) {
                error = "the Android template's sentinels moved again after a rebuild with the settings written in: " + missing.begin()->second;
                return false;
            }
            if (!recordMovedSettings(request.root, baseFingerprint, missing, error)) return false;
            continue;
        }

        // the bundle's config, as bundletool reads it back
        GradleBuild bundleBuild = build;
        bundleBuild.format = "aab";
        const fs::path bundle = fullBuildOutput(bundleBuild);
        std::string config;
        if (bundle.empty()) {
            error = "the Android template build made no bundle";
            return false;
        }
        if (!templateBundleConfig(build.tools.jdk / "bin" / "java", request.bundletool, bundle, config, error)) return false;
        if (!templateWrite(build.templateOut / "bundle" / "BundleConfig.json", config, error)) return false;
        if (!templateWrite(build.templateOut / "android-deps.json", canonicalJson(deps) + "\n", error)) return false;

        nlohmann::json meta = nlohmann::json::object();
        meta["fingerprint"] = result.fingerprint;
        meta["created"] = templateNow();
        meta["deps"] = deps;
        meta["build_type"] = build.inputs.development ? "development" : "release";
        meta["application_id"] = build.inputs.applicationId;
        meta["player_version"] = build.inputs.playerVersion;
        meta["tools"] = deps["tools"];
        meta["sentinels"] = {{SETTING_LABEL, SENTINEL_LABEL}, {SETTING_FULLSCREEN, SENTINEL_FULLSCREEN},
                             {SETTING_KEEP_SCREEN_ON, SENTINEL_KEEP_SCREEN_ON}, {"theme", SENTINEL_THEME}};
        meta["expected_sentinels"] = expected;
        meta["moved"] = build.inputs.moved;
        meta["icons"] = iconResourceNames();
        std::string gradleText;
        if (templateReadText(build.templateOut / "gradle-template.json", gradleText)) {
            const nlohmann::json gradleMeta = nlohmann::json::parse(gradleText, nullptr, false);
            if (gradleMeta.is_object()) meta["gradle"] = gradleMeta;
        }
        if (!writeTemplateJson(build.templateOut, meta, error)) return false;
        if (!installTemplate(build.templateOut, request.root, result.fingerprint, error)) return false;
        result.built = true;
        evictTemplates(request.root, KEEP_TEMPLATES, result.fingerprint);
        return true;
    }
    error = "the Android template could not be built";
    return false;
}

}  // namespace jasperengine::editor::platform::androidtemplate
