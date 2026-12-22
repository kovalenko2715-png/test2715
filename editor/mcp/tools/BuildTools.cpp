// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// W5: async export/build/run players
//
//   get_build_info     Build Settings state: modes, tools, output dirs, graphics APIs, shaders
//   get_build_report   an export's Build Report, a comparison with another, why files ship (shipping group)
//   build_project      export / build a player as a job (replaces export_project)
//   generate_shaders   compile shader sets as a job (replaces the legacy blocking one)
//   run_build          launch a built Desktop player, capture its log and a screenshot, stop it
//
// Builds never block the main thread: Exporter::startExport runs on its own thread (it hops to
// the main thread to save scenes, which keeps running since tool handlers return at once) and a
// watcher thread forwards its progress and log lines (Out) into the McpJob.
#include "export/PlayContentCheck.h"
#include "util/CppIdentifier.h"
#include "McpTools.h"
#include "util/BuildDiagnostics.h"
#include "util/SourceLocation.h"
#include "util/ProjectChecks.h"

#include "mcp/McpCall.h"
#include "mcp/McpContext.h"
#include "mcp/McpJobs.h"
#include "mcp/McpRefs.h"
#include "util/SafeWrite.h"
#include "mcp/McpRegistry.h"
#include "mcp/McpSchema.h"
#include "mcp/McpValues.h"

#include "jobs/JobSystem.h"
#include "App.h"
#include "EditorHost.h"
#include "AppSettings.h"
#include "Exporter.h"
#include "Generator.h"
#include "Out.h"
#include "Project.h"
#include "util/NativePluginMerge.h"
#include "command/type/ShaderOverridesCmd.h"
#include "cook/BuildReport.h"
#include "cook/BuildReportHistory.h"
#include "cook/Reachability.h"
#include "export/SizeBudget.h"
#include "ShippingTypes.h"
#include "players/PlayerRuntimes.h"
#include "platform/AndroidTools.h"
#include "platform/IosProject.h"
#include "platform/ExternalTools.h"
#include "toolchains/Toolchains.h"
#include "util/BuiltPlayers.h"
#include "buildprofile/BuildProfile.h"
#include "io/FileUtils.h"
#include "BuildDevices.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundlePack.h"
#include "bundle/BundlePanelData.h"
#include "bundle/BundlePlay.h"
#include "pool/ShaderPool.h"
#include "util/Base64.h"
#include "util/FileUtils.h"
#include "mcp/McpServer.h"
#include "recorder/RecordInput.h"
#include "input/InputScript.h"
#include "player/RunControl.h"

#include "stb_image.h"
#include "stb_image_resize2.h"
#include "stb_image_write.h"
#include "asset/ExcludedFolders.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <fstream>
#include <future>
#include <map>
#include <cstdint>
#ifndef _WIN32
#include <sys/stat.h>
#endif
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace jasperengine::editor::mcp {

namespace {

namespace fs = std::filesystem;

// ------------------------------------------------------------------ X11 capture (defined at the end of the file)

struct ScreenCapture {
    bool ok = false;
    std::vector<uint8_t> png;
    int width = 0;
    int height = 0;
    std::string note;
};

// Top-level windows of the display (stacking order), empty without X11
std::vector<unsigned long> listTopLevelWindows();
// The player's window: the viewable one whose _NET_WM_PID is pid, else the topmost one not in
// `before` (the windows as it started: a player built before sokol_app set _NET_WM_PID); with no
// `before`, pid only. 0 when there is none (yet): never a window that was there before it
unsigned long findPlayerWindow(long pid, const std::vector<unsigned long>* before);
// The window's pixels read from the screen; no image when it is not shown (never the whole
// screen). maxWidth scales the image down.
ScreenCapture captureWindow(unsigned long window, int maxWidth);

// ------------------------------------------------------------------ player input (X11, at the end)

// One timed input action of run_build's input script
struct PlayerAction {
    enum Kind { KeyDown, KeyUp, ButtonDown, ButtonUp, Move, ReleaseAll, Screenshot };
    Kind kind = Move;
    double at = 0.0;               // seconds after the input starts
    unsigned long keysym = 0;
    int button = 1;                // X buttons: 1 left, 2 middle, 3 right, 4-7 scroll
    double x = 0.0, y = 0.0;       // window pixels, or 0..1 when normalized
    bool normalized = false;
};

// Why input can't reach a player here ("" = it can)
std::string playerInputUnsupported();
// X keysym of a key name (space, a, 0, left, enter, f1, shift, kp_0...), 0 if unknown
unsigned long playerKeysym(const std::string& name);
// X keysym of a character, with shift when it needs it; 0 if it has none
unsigned long playerCharKeysym(uint32_t codepoint, bool& shift);
// A connection sending input (XTest, else XSendEvent) to one window; null if none
struct PlayerInputSender;
PlayerInputSender* openPlayerInput(std::string& method, std::string& error);
// "" when sent
std::string sendPlayerAction(PlayerInputSender* sender, unsigned long window, const PlayerAction& action);
// Releases what is still held and closes the connection
void closePlayerInput(PlayerInputSender* sender, unsigned long window);
// {x, y, width, height} of the window on the screen
bool playerWindowRect(unsigned long window, int& x, int& y, int& width, int& height);

// ------------------------------------------------------------------ helpers

std::string lowerText(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

const char* modeName(ExportMode mode) {
    switch (mode) {
        case ExportMode::SourceCode: return "source";
        case ExportMode::Desktop: return "desktop";
        case ExportMode::Web: return "web";
        case ExportMode::Player: return "player";
    }
    return "source";
}

// AppSettings key of the remembered output dir (ExportWindow::localExportMode)
const char* settingsModeKey(ExportMode mode) {
    return mode == ExportMode::SourceCode ? "sourceCode" : mode == ExportMode::Desktop ? "desktop" : "web";
}

const char* hostPlatformName() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

// Graphics APIs a Desktop player of this host can use (the Build Settings window's)
const std::vector<ShaderBackend>& desktopBackends() {
    return hostDesktopBackends();
}

// Source Code presets per target platform (the Build Settings window's)
bool platformBackends(const std::string& platform, std::set<ShaderBackend>& out) {
    BuildPlatform target;
    if (!parseBuildPlatform(platform, target)) return false;
    out = sourceExportBackends(target);
    return true;
}

const BuildPlatform allBuildPlatforms[] = {BuildPlatform::Windows, BuildPlatform::Linux, BuildPlatform::MacOS, BuildPlatform::Android,
                                           BuildPlatform::IOS, BuildPlatform::Web};

// Project Settings > Player > Target Platforms, in BuildPlatform order
std::vector<std::string> targetPlatformNames(const Project* project) {
    std::vector<std::string> names;
    for (BuildPlatform platform : allBuildPlatforms)
        if (project->isTargetPlatform(platform)) names.push_back(buildPlatformName(platform));
    return names;
}

// a source export with no graphics APIs picked: this computer's presets while it is a target (every
// project before Target Platforms), else the presets of the platforms the game ships on
std::set<ShaderBackend> targetPlatformsBackends(const Project* project) {
    if (project->isTargetPlatform(hostBuildPlatform())) return sourceExportBackends(hostBuildPlatform());
    std::set<ShaderBackend> backends;
    for (BuildPlatform platform : allBuildPlatforms) {
        if (!project->isTargetPlatform(platform)) continue;
        const std::set<ShaderBackend> preset = sourceExportBackends(platform);
        backends.insert(preset.begin(), preset.end());
    }
    return backends;
}

std::string backendToken(ShaderBackend backend) {
    return ShaderPool::getShaderBackendCliToken(backend);
}

Json backendList(const std::set<ShaderBackend>& backends) {
    Json list = Json::array();
    for (ShaderBackend b : backends) list.push_back(backendToken(b));
    return list;
}

// "0x..." (ShaderPool::getShaderKeyText): the packed hex a key always had while its
// properties fit in 32 bits, the 24-digit wide form beyond
std::string shaderKeyText(ShaderKey key) {
    return ShaderPool::getShaderKeyText(key);
}

bool parseShaderKey(const Json& value, ShaderKey& out) {
    try {
        // a number: the legacy packed key
        if (value.is_number_unsigned()) {
            out = ShaderPool::unpackLegacyKey(value.get<uint64_t>());
            return true;
        }
        if (value.is_number_integer() && value.get<long long>() >= 0) {
            out = ShaderPool::unpackLegacyKey(static_cast<uint64_t>(value.get<long long>()));
            return true;
        }
        if (value.is_string()) {
            return ShaderPool::parseShaderKeyText(value.get<std::string>(), out);
        }
    } catch (...) {
    }
    return false;
}

// A key, or a shader spec as the CLI takes it ("mesh:Ult", "uieffect/<name>[:Flt]",
// "uieffect/all": several keys)
bool parseShaderKeys(const Json& value, std::vector<ShaderKey>& out) {
    ShaderKey key;
    if (parseShaderKey(value, key)) {
        out.push_back(key);
        return true;
    }
    return value.is_string() && ShaderPool::expandShaderSpec(value.get<std::string>(), out);
}

std::string shaderName(ShaderKey key) {
    return Exporter::getShaderDisplayName(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key),
                                          ShaderPool::getCustomIdFromKey(key));
}

// Build Settings > Shaders edits: clear (or reset), remove (from both lists), add, exclude, in that
// order onto `next`; a key ends in at most one list
bool editShaderOverrides(const Json& shaders, ShaderOverrides& next, std::string& error) {
    if ((shaders.contains("clear") && shaders["clear"].is_boolean() && shaders["clear"].get<bool>()) ||
        (shaders.contains("reset") && shaders["reset"].is_boolean() && shaders["reset"].get<bool>())) {
        next.additions.clear();
        next.exclusions.clear();
    }
    for (const char* field : {"remove", "add", "exclude"}) {
        if (!shaders.contains(field)) continue;
        if (!shaders[field].is_array()) {
            error = std::string("shaders.") + field + " must be a list of shader keys (from get_build_info include_shaders).";
            return false;
        }
        for (const Json& item : shaders[field]) {
            std::vector<ShaderKey> parsed;
            if (!parseShaderKeys(item, parsed)) {
                error = "Bad shader key " + item.dump() + ": use the key strings get_build_info lists (\"0x...\") or a spec "
                        "(\"uieffect/<name>[:Flt]\").";
                return false;
            }
            for (ShaderKey key : parsed) {
                key = ShaderPool::normalizeKey(key);
                next.additions.erase(key);
                next.exclusions.erase(key);
                if (std::string(field) == "add") next.additions.insert(key);
                else if (std::string(field) == "exclude") next.exclusions.insert(key);
            }
        }
    }
    return true;
}

// One project undo step (ShaderOverridesCmd) when the overrides change; saves project.yaml
bool commitShaderOverrides(Project* project, const ShaderOverrides& next, std::string& error) {
    const ShaderOverrides& current = project->getShaderOverrides();
    if (next.additions == current.additions && next.exclusions == current.exclusions) return true;
    auto* command = new ShaderOverridesCmd(project, current, next);
    command->setNoMerge();
    if (!project->getProjectCommandHistory()->addCommand(command)) {
        error = "The shader overrides could not be changed (see the console).";
        return false;
    }
    return true;
}

Json shaderOverridesJson(const ShaderOverrides& overrides) {
    Json additions = Json::array();
    Json exclusions = Json::array();
    for (ShaderKey key : overrides.additions) additions.push_back({{"key", shaderKeyText(key)}, {"name", shaderName(key)}});
    for (ShaderKey key : overrides.exclusions) exclusions.push_back({{"key", shaderKeyText(key)}, {"name", shaderName(key)}});
    return Json{{"added", additions}, {"excluded", exclusions}};
}

std::string appName(Project* project) {
    return project->getName().empty() ? "jasperengine-project" : toIdentifier(project->getName());
}

// The file starts like a native executable: ELF, Mach-O (thin or universal) or PE
std::string executableName(Project* project) {
#ifdef _WIN32
    return appName(project) + ".exe";
#else
    return appName(project);
#endif
}

// A player build's remembered output dir: this computer's platform keeps the Desktop one, the web
// the Web one, the others their own (S30)
std::string playerSettingsKey(BuildPlatform platform) {
    if (platform == hostBuildPlatform()) return "desktop";
    if (platform == BuildPlatform::Web) return "web";
    return std::string("player-") + buildPlatformName(platform);
}

fs::path defaultPlayerDir(Project* project, BuildPlatform platform) {
    const fs::path file = project->getProjectPath() / "project.yaml";
    const std::string key = playerSettingsKey(platform);
    fs::path dir = AppSettings::getExportTargetDir(file, key);
    if (!dir.empty()) return dir;
    const fs::path base = AppSettings::getDefaultExportDirectory();
    if (!base.empty()) return base / (appName(project) + "-" + key);
    return project->getProjectInternalPath() / "builds" / key;
}

fs::path defaultOutputDir(Project* project, ExportMode mode) {
    const fs::path file = project->getProjectPath() / "project.yaml";
    fs::path dir = AppSettings::getExportTargetDir(file, settingsModeKey(mode));
    if (!dir.empty()) return dir;
    const fs::path base = AppSettings::getDefaultExportDirectory();
    if (!base.empty()) return base / (appName(project) + "-" + modeName(mode));
    return project->getProjectInternalPath() / "builds" / modeName(mode);
}

// The folder a build goes to when no output_dir is given: a player's is its platform's
fs::path buildDefaultDir(Project* project, ExportMode mode, BuildPlatform platform) {
    return mode == ExportMode::Player ? defaultPlayerDir(project, platform) : defaultOutputDir(project, mode);
}

// An output folder an agent may build into: the build's default (buildDefaultDir), the user's saved
// export folder for the build, the default export location (or anything below one of them), or a
// folder inside the project's trusted roots. Both outside folders are the user's: an agent can't set
// either (MCP never persists an output folder, and preferences.default_export_dir is read-only over MCP).
// "" when allowed, else the refusal (the agent can't make the editor write a build anywhere else).
// `bundles`: an export of content bundles, whose own default sits beside the player's (bundlepanel::outputDirFor)
std::string outputDirRefusal(Project* project, const fs::path& outputDir, ExportMode mode, BuildPlatform platform, bool bundles = false) {
    const fs::path where = safewrite::resolvedPath(outputDir);
    auto below = [&](const fs::path& dir) {
        if (dir.empty()) return false;
        const fs::path real = safewrite::resolvedPath(dir);
        return !real.empty() && !where.empty() && safewrite::isAtOrBelow(where, real);
    };
    // never under a hidden ('.'-named) component (.jasperengine and the like): a build there would
    // write through the editor's own folders. Checked against every trusted root and the export
    // folders, where the output resolves.
    auto hiddenUnder = [&](const fs::path& dir) {
        if (dir.empty() || where.empty()) return false;
        const fs::path real = safewrite::resolvedPath(dir);
        if (real.empty() || !safewrite::isAtOrBelow(where, real)) return false;
        for (const fs::path& part : where.lexically_relative(real)) {
            const std::string name = safewrite::comparableName(part);
            if (!name.empty() && name[0] == '.' && name != "." && name != "..") return true;
        }
        return false;
    };
    // the build's own default is the editor's choice, also when it is the project's .jasperengine/builds
    const fs::path ownDefault = bundles ? bundlepanel::outputDirFor(buildDefaultDir(project, mode, platform)) : buildDefaultDir(project, mode, platform);
    if (below(ownDefault) && !hiddenUnder(ownDefault)) return std::string();
    const fs::path file = project->getProjectPath() / "project.yaml";
    const std::string key = mode == ExportMode::Player ? playerSettingsKey(platform) : settingsModeKey(mode);
    std::vector<fs::path> allowed = { AppSettings::getExportTargetDir(file, key), AppSettings::getDefaultExportDirectory() };
    for (const fs::path& root : McpRefs::trustedRoots(project)) allowed.push_back(root);
    const std::string fallback = "use " + FileUtils::pathToGenericUtf8(ownDefault) + ", the default output folder.";
    for (const fs::path& dir : allowed) {
        if (hiddenUnder(dir)) {
            return "output_dir " + FileUtils::pathToGenericUtf8(outputDir) + " resolves under a hidden folder (.jasperengine and the "
                   "like are the editor's): choose an output folder that is not inside one, or " + fallback;
        }
    }
    for (const fs::path& dir : allowed) {
        if (below(dir)) return std::string();
    }
    return "output_dir " + FileUtils::pathToGenericUtf8(outputDir) + " is not the export folder chosen for this project, the default "
           "export location or a folder of the project. Fix: choose the output folder in Build Settings (or Preferences' default "
           "export folder), or " + fallback;
}

std::string stripAnsi(const std::string& line) {
    return BuildDiagnostics::stripAnsi(line);
}

// ------------------------------------------------------------------ compiler diagnostics

// the editor's one parser of build output lines (util/BuildDiagnostics.h)
using Diagnostic = BuildDiagnostic;

// ------------------------------------------------------------------ build runs

// A log file opened once beneath the project (util/SafeWrite.h: no link on the way followed) and
// kept open while the run writes it
class LogFile {
public:
    LogFile() = default;
    LogFile(const LogFile&) = delete;
    LogFile& operator=(const LogFile&) = delete;
    ~LogFile() { close(); }
    bool open(const fs::path& root, const fs::path& path) {
        close();
        std::string error;
        // the build log lives in the editor's internal logs folder (.jasperengine/logs), which an
        // MCP call's deny-by-default guard refuses: the editor names it so its own log opens
        safewrite::EditorInternal ownLog(path.parent_path());
        file = safewrite::openFileResolvedBeneath(root, path, false, error);
        if (!file) Out::warning("No log file for this run: %s", error.c_str());
        return file != nullptr;
    }
    explicit operator bool() const { return file != nullptr; }
    void write(const std::string& text) {
        if (file) std::fwrite(text.data(), 1, text.size(), file);
    }
    void flush() {
        if (file) std::fflush(file);
    }
    void close() {
        if (file) std::fclose(file);
        file = nullptr;
    }

private:
    std::FILE* file = nullptr;
};

struct BuildRun {
    JobPtr job;
    ExportMode mode = ExportMode::SourceCode;
    bool shadersOnly = false;
    ExportConfig config;
    fs::path projectPath;
    std::string executableName;
    fs::path producedExecutable;          // the player the exporter actually wrote (Desktop)
    std::mutex mutex;                     // guards exporter
    std::unique_ptr<Exporter> exporter;
    jobs::Task<void> worker;              // generate_shaders: Exporter::generateShaders on the process channel
    uint64_t logCursor = 0;
    BuildRunDiagnostics diagnostics;     // the build's own: an attempt it retried is dropped (Exporter abandonedLogId)
    LogFile logFile;
    fs::path logPath;
    ExportResult result;                  // a player build's report (taken before the exporter goes)
    std::string next;                     // the success result's next: a platform the game does not target
    Json unreadableScenes = Json::array();  // generate_shaders: the scenes its list could not read (R4)
    // build_project run_device: the device run after the build (docs/specs/build-and-run-on-device.md R22)
    std::shared_ptr<builddevice::BuildDeploy> deploy;
    uint64_t workFiles = 0;               // S99: what the estimate's model counted (the Assets folder)
    uint64_t workBytes = 0;
};

// Never destroyed: a build still running at exit must not be joined from a static destructor
// (its thread may wait for the main thread, which no longer runs)
struct BuildManager {
    std::mutex mutex;
    std::shared_ptr<BuildRun> active;
    Json lastBuild = nullptr;             // the last finished build's result
    fs::path lastExecutable;              // the last Desktop player built
    JobPtr shaderList;                    // get_build_info's reading of closed scenes, while it runs
};

BuildManager& manager() {
    static BuildManager* instance = new BuildManager();
    return *instance;
}

void consumeLog(BuildRun& run, const LogEntry& entry) {
    std::string prefix;
    switch (entry.type) {
        case LogType::Error: prefix = "[error] "; break;
        case LogType::Warning: prefix = "[warning] "; break;
        default: break;
    }
    // one entry may carry several lines
    std::stringstream ss(entry.message);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        run.job->log(prefix + line);
        if (run.logFile) run.logFile.write(prefix + line + "\n");
        run.diagnostics.add(line, entry.id);
    }
}

Json diagnosticsJson(const BuildRun& run, const std::string& severity) {
    Json list = Json::array();
    for (const Diagnostic& d : run.diagnostics.kept()) {
        if (d.severity != severity) continue;
        Json item = {{"file", d.file}, {"line", d.line}, {"message", d.message}};
        if (d.column > 0) item["column"] = d.column;
        if (!d.code.empty()) item["code"] = d.code;
        const std::string projectFile = projectFileFor(run.projectPath, d.file);
        if (!projectFile.empty()) item["project_file"] = projectFile;
        list.push_back(item);
    }
    return list;
}

Json artifactsJson(const fs::path& dir) {
    Json list = Json::array();
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return list;
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        names.push_back(FileUtils::pathToUtf8(entry.path().filename()) + (entry.is_directory(ec) ? "/" : ""));
    }
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) list.push_back(name);
    return list;
}

// S99 R10, R11: what the build weighs, and the Download Budget it was held to. Returns the next
// step when the build is over its budget: the tools that inspect its largest category.
std::string addBuildSizes(const ExportResult& report, Json& result) {
    if (report.buildReport.empty()) return std::string();
    result["build_report"] = FileUtils::pathToGenericUtf8(report.buildReport);
    result["build_bytes"] = report.buildBytes;
    result["build_categories"] = BuildReport::categoriesJson(report.buildCategories);
    Json top = Json::array();
    for (size_t i = 0; i < report.largestFiles.size() && i < 5; i++)
        top.push_back({{"path", report.largestFiles[i].path}, {"bytes", report.largestFiles[i].bytes}});
    result["top_files"] = top;
    if (report.downloadBytesGzip) result["download_bytes_gzip"] = report.downloadBytesGzip;   // the name says it is an estimate
    if (!report.downloadBudgetBytes) return std::string();
    BuildReport sizes;
    sizes.categories = report.buildCategories;
    const auto largest = sizes.largestCategories(3);
    const uint64_t actual = report.downloadBytesGzip ? report.downloadBytesGzip : report.buildBytes;
    Json categories = Json::array();
    for (const auto& [name, bytes] : largest) categories.push_back({{"category", name}, {"bytes", bytes}});
    result["download_budget"] = {{"budget_bytes", report.downloadBudgetBytes}, {"actual_bytes", actual},
                                 {"over", actual > report.downloadBudgetBytes}, {"largest_categories", categories}};
    if (actual <= report.downloadBudgetBytes || largest.empty()) return std::string();
    const std::string& family = report.downloadBudgetFamily;
    const std::string& category = largest.front().first;
    std::string inspect;
    if (category == "textures")
        // the cooked files in top_files are hashes, and the tools are outside core: without both an agent stops at the hashes
        inspect = "get_texture_cook_report {\"platforms\": [\"" + family + "\"]} (tool_groups: assets_pipeline) names the source texture of "
                  "each cooked file with its disk bytes; set_texture_import_settings lowers max_size or quality";
    else if (category == "models")
        inspect = "inspect_models {\"platform\": \"" + family + "\"} lists each model's download; set_model_import_settings shrinks them";
    else if (category == "engine")
        inspect = "modules and module_reasons say why each engine module ships; set_project_settings {\"player.strip_engine_code\": true} "
                  "leaves out the unused ones";
    else
        inspect = "top_files names the largest files; list_assets {\"details\": true} sizes the project's";
    return "Over the Download Budget: " + category + " is the largest category (" + BuildReport::formatBytes(largest.front().second) + "). " + inspect + ".";
}

// S99 R13: a build's history kind (platform and method: their times differ by minutes)
std::string buildHistoryKind(ExportMode mode, BuildPlatform platform, jobmodel::BuildKind kind) {
    if (mode == ExportMode::SourceCode) return "build_project:source";
    if (mode != ExportMode::Player) return std::string("build_project:") + modeName(mode);
    return std::string("build_project:") + buildPlatformName(platform) + (kind == jobmodel::BuildKind::Prebuilt ? ":prebuilt" : ":compiled");
}

jobmodel::BuildKind buildModelKind(ExportMode mode, BuildPlatform platform, bool prebuilt) {
    if (mode == ExportMode::SourceCode) return jobmodel::BuildKind::Source;
    if (mode == ExportMode::Player && prebuilt) return jobmodel::BuildKind::Prebuilt;
    return mode == ExportMode::Web || (mode == ExportMode::Player && platform == BuildPlatform::Web) ? jobmodel::BuildKind::CompiledWeb
                                                                                                    : jobmodel::BuildKind::CompiledDesktop;
}

// S99 R13: the estimate at submit: the files and bytes of the Assets folder, and the method the
// exporter will pick (chooseBuildMethod, as get_build_info shows it)
void estimateBuildJob(BuildRun& run, Project* project) {
    std::error_code ec;
    size_t seen = 0;
    for (auto it = fs::recursive_directory_iterator(project->getAssetsPath(), fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator() && seen < 200000; it.increment(ec), seen++) {
        std::error_code entryError;
        if (ExcludedFolders::isExcluded(it->path())) { it.disable_recursion_pending(); continue; }
        if (!it->is_regular_file(entryError)) continue;
        const uintmax_t size = it->file_size(entryError);
        run.workFiles++;
        if (!entryError) run.workBytes += size;
    }
    bool prebuilt = false;
    uint64_t bytes = 0;
    if (run.mode == ExportMode::Player) {
        std::string findError;
        const std::optional<PlayerInfo> runtime = PlayerRuntimes::find(
            Exporter::playerIdFor(run.config, run.config.developmentBuild || project->isDevelopmentBuild()), run.config.playersDir, false, findError);
        const BuildMethodChoice choice = Exporter::chooseBuildMethod(project, run.config, runtime ? &*runtime : nullptr);
        prebuilt = choice.method == BuildMethod::Prebuilt && runtime;
        if (prebuilt && runtime->shippedBytes > 0) bytes = runtime->shippedBytes + run.workBytes;
    }
    const jobmodel::BuildKind kind = buildModelKind(run.mode, run.config.platform, prebuilt);
    run.job->estimateFor(project->getProjectPath(), buildHistoryKind(run.mode, run.config.platform, kind),
                         jobmodel::buildSeconds(kind, run.workFiles, run.workBytes), bytes);
}

// S99 R14: the downgrades the build took; a build whose method was not the one estimated records
// its measure against the model of what ran
void reportBuildJob(BuildRun& r) {
    for (const BuildFallback& f : r.result.fallbacks) r.job->addFallback({f.step, f.from, f.to, f.reason});
    if (r.mode != ExportMode::Player || r.shadersOnly || r.result.methodUsed == BuildMethod::Auto) return;
    const jobmodel::BuildKind kind = buildModelKind(r.mode, r.config.platform, r.result.methodUsed == BuildMethod::Prebuilt);
    r.job->setHistoryModel(buildHistoryKind(r.mode, r.config.platform, kind), jobmodel::buildSeconds(kind, r.workFiles, r.workBytes));
}

void finishRun(const std::shared_ptr<BuildRun>& run, const ExportProgress& progress) {
    BuildRun& r = *run;
    reportBuildJob(r);
    Json result = {
        {"mode", r.shadersOnly ? "shaders" : modeName(r.mode)},
        {"errors", diagnosticsJson(r, "error")},
        {"warnings", diagnosticsJson(r, "warning")},
        {"error_count", r.diagnostics.errorCount()},
        {"warning_count", r.diagnostics.warningCount()},
        {"log_file", FileUtils::pathToGenericUtf8(r.logPath)}
    };
    const fs::path outputDir = r.shadersOnly || r.mode == ExportMode::SourceCode ? r.config.targetDir : r.config.destinationDir;
    result["output_dir"] = FileUtils::pathToGenericUtf8(outputDir);

    if (r.mode == ExportMode::Player) {
        const ExportResult& report = r.result;
        result["platform"] = buildPlatformName(r.config.platform);
        if (!report.buildProfile.empty()) result["profile"] = report.buildProfile;
        result["method_used"] = buildMethodName(report.methodUsed);
        result["compile_reasons"] = report.compileReasons;
        result["carried"] = report.carried;
        result["player_id"] = report.playerId;
        // S103 R15: an Android Compile build's route, template and ABIs
        if (report.androidRoute != AndroidRoute::None) {
            result["android_route"] = androidRouteName(report.androidRoute);
            if (!report.androidTemplate.empty()) result["android_template"] = report.androidTemplate;
            result["android_abis"] = report.androidAbis;
        }
        // S34: the engine modules the build ships, and the first reason of each
        result["modules"] = report.modules;
        for (const std::string& module : report.modules)
            for (const ModuleEvidence& item : report.moduleEvidence)
                if (item.module == module) {
                    result["module_reasons"][module] = item.where + ": " + item.what;
                    break;
                }
        if (!report.contentManifest.empty()) result["content_manifest"] = FileUtils::pathToGenericUtf8(report.contentManifest);
        // content-bundles R44, R58: what Protect Content gave the game's build, as the build applied it
        if (!report.protection.empty()) result["protection"] = report.protection;
        // R13, R44: each bundle the export wrote
        if (!r.config.bundle.empty()) {
            Json written = Json::array();
            for (const ExportedBundle& bundle : report.bundles) {
                Json warnings = Json::array();
                for (const BuildWarning& warning : bundle.warnings) warnings.push_back({{"code", warning.code}, {"message", warning.message}});
                written.push_back({{"name", bundle.name}, {"file", FileUtils::pathToGenericUtf8(bundle.file)}, {"download_bytes", bundle.downloadBytes},
                                   {"unpacked_bytes", bundle.unpackedBytes}, {"also_in_bytes", bundle.alsoInBytes}, {"warnings", warnings},
                                   {"catalog", FileUtils::pathToGenericUtf8(bundle.catalog)}});
            }
            result["bundles"] = written;
        }
        // Windows Code Signing (absent when it is off)
        if (!report.signingTool.empty())
            result["signed"] = {{"tool", report.signingTool}, {"files", report.signedFiles}, {"kept", report.signingKept}};
    }
    // S102 R12: a compiled build's engine library, why it is not the prebuilt one, and its fix
    if (!r.result.engineLibrary.empty()) {
        result["engine_library"] = r.result.engineLibrary == "prebuilt" ? "prebuilt " + r.result.engineLibraryId : r.result.engineLibrary;
        result["engine_library_reasons"] = r.result.engineLibraryReasons;
        if (!r.result.engineLibraryNext.empty()) result["next"] = r.result.engineLibraryNext;
    }
    // every mode's warnings (W-..., next to the compiler's: a source export ships the same clips and
    // notices) and notes
    for (const BuildWarning& warning : r.result.warnings) result["warnings"].push_back({{"code", warning.code}, {"message", warning.message}});
    if (!r.result.notes.empty()) result["notes"] = r.result.notes;
    const std::string budgetNext = addBuildSizes(r.result, result);
    if (progress.finished && !progress.failed && r.deploy && !r.deploy->result.ok) {
        // built, but the device run failed: the error names the fix
        result["step"] = "device";
        r.job->fail("Built, but the run on " + r.deploy->device.name + " failed: " + r.deploy->result.error + ".", result);
    } else if (progress.finished && !progress.failed) {
        result["artifacts"] = artifactsJson(outputDir);
        // S98 REQ-10: what Asset Stripping and Exclude From Build left out, listed in the report
        if (!r.result.buildReport.empty()) {
            result["build_report"] = FileUtils::pathToGenericUtf8(r.result.buildReport);
            result["stripped_count"] = r.result.strippedCount;
            result["stripped_bytes"] = r.result.strippedBytes;
            if (r.result.strippedCount > 0)
                result["next"] = (result.contains("next") ? result["next"].get<std::string>() + "; " : std::string()) +
                                 "build_report lists each asset left out and why; a path a script builds that no Lua string literal starts "
                                 "(a scene name, C++, a path put together in another file) needs its file in player.always_include (set_project_settings)";
        }
        std::string message;
        if (!r.config.bundle.empty()) {
            std::string names;
            for (const ExportedBundle& bundle : r.result.bundles)
                names += (names.empty() ? "" : ", ") + bundle.name + " (" + BuildReport::formatBytes(bundle.downloadBytes) + ")";
            message = "Exported bundle(s) " + (names.empty() ? r.config.bundle : names) + " for " + buildPlatformName(r.config.platform) + " to " +
                      FileUtils::pathToGenericUtf8(outputDir) + ".";
            r.next = (r.next.empty() ? std::string() : r.next + "; ") +
                     "run_build {bundles: [file]} puts a file in a built player's data://bundles/ to test the mount";
        } else if (r.mode == ExportMode::Player) {
            const ExportResult& report = r.result;
            if (!report.executable.empty()) result["executable"] = FileUtils::pathToGenericUtf8(report.executable);
            message = std::string("Built ") + buildPlatformName(r.config.platform) + " (" +
                      (report.methodUsed == BuildMethod::Prebuilt ? "prebuilt player " + report.playerId : "compiled") + ") in " +
                      FileUtils::pathToGenericUtf8(outputDir) + ".";
            for (const std::string& note : report.notes) message += " " + note + ".";
            if (r.config.platform == hostBuildPlatform() && !report.executable.empty()) {
                message += " Try it with run_build.";
                // its full identity, as the Desktop mode's below: run_build runs only this file, unchanged
                builtplayers::record(r.projectPath / ".jasperengine", report.executable, modeName(ExportMode::Desktop));
                std::lock_guard<std::mutex> lock(manager().mutex);
                manager().lastExecutable = report.executable;
            }
        } else if (r.shadersOnly) {
            message = "Shaders generated in " + FileUtils::pathToGenericUtf8(outputDir) + ".";
            if (!r.unreadableScenes.empty()) {
                result["unreadable_scenes"] = r.unreadableScenes;
                message += " " + std::to_string(r.unreadableScenes.size()) + " scene(s) could not be read: see result.unreadable_scenes.";
            }
        } else if (r.mode == ExportMode::Desktop) {
            // the file the exporter wrote (its name fixed when the export started), not one computed
            // from the project now: a rename meanwhile can't make another file the recorded player
            const fs::path exe = r.producedExecutable.empty() ? outputDir / r.executableName : r.producedExecutable;
            result["executable"] = FileUtils::pathToGenericUtf8(exe);
            message = "Built the Desktop player " + FileUtils::pathToGenericUtf8(exe) + ". Try it with run_build.";
            // record its full identity so run_build runs only this file, unchanged (util/BuiltPlayers.h);
            // still inside the job (edits refused until it succeeds below)
            if (!r.producedExecutable.empty()) {
                builtplayers::record(r.projectPath / ".jasperengine", r.producedExecutable, modeName(ExportMode::Desktop));
            }
            std::lock_guard<std::mutex> lock(manager().mutex);
            manager().lastExecutable = exe;
        } else {
            message = "Exported the C++ source project to " + FileUtils::pathToGenericUtf8(outputDir) +
                      ". Build it with: cmake -S <dir> -B <dir>/build -DCMAKE_BUILD_TYPE=Release && cmake --build <dir>/build "
                      "(see its README / jasperengine.py for mobile and web).";
            result["how_to_build"] = "cmake -S \"" + FileUtils::pathToGenericUtf8(outputDir) + "\" -B \"" + FileUtils::pathToGenericUtf8(outputDir / "build") +
                                     "\" -DCMAKE_BUILD_TYPE=Release && cmake --build \"" + FileUtils::pathToGenericUtf8(outputDir / "build") + "\"";
        }
        if (r.diagnostics.warningCount()) message += " " + std::to_string(r.diagnostics.warningCount()) + " compiler warning(s).";
        if (!r.result.warnings.empty()) message += " " + std::to_string(r.result.warnings.size()) + " build warning(s): see warnings.";
        if (r.deploy) {
            result["device"] = builddevice::resultJson(*r.deploy);
            message = r.deploy->result.installed == "patched"
                          ? "Patched " + r.deploy->device.name + " (" + std::to_string(r.deploy->result.pushedFiles) + " files, no reinstall) and launched the game."
                          : message + " Installed on " + r.deploy->device.name + " and launched.";
            if (!r.deploy->result.url.empty()) message += " " + r.deploy->result.url;
            r.next = builddevice::nextHint(*r.deploy) + (r.next.empty() ? "" : "; " + r.next);
        }
        // every hint that applies: the build's own (a non-target platform), Asset Stripping's and the Download Budget's
        std::string next = r.next;
        if (result.contains("next")) next = next.empty() ? result["next"].get<std::string>() : next + "; " + result["next"].get<std::string>();
        if (!budgetNext.empty()) next = next.empty() ? budgetNext : next + "; " + budgetNext;
        for (const BuildWarning& warning : r.result.warnings) {
            std::string hint;
            if (warning.code == "W-SCRIPT-SHADER-VARIANTS")
                hint = "W-SCRIPT-SHADER-VARIANTS: set_project_settings graphics.runtime_shaders true, or edit_build_shaders "
                       "add the keys, or play the scenes that make the objects and stop (Stop adds their variants to "
                       "ShaderWarmup.json); then build again";
            else if (warning.code == "W-ANDROID-MIN-SDK")
                hint = "W-ANDROID-MIN-SDK: set_project_settings android.min_sdk " + std::to_string(AndroidProjectSettings::MIN_SDK_FLOOR) +
                       " or higher";
            if (!hint.empty()) next = next.empty() ? hint : next + "; " + hint;
        }
        if (!next.empty()) result["next"] = next;
        r.job->succeed(message, result);
    } else if (r.job->cancelRequested()) {
        r.job->markCancelled("Build cancelled.");
    } else {
        std::string message = progress.errorMessage.empty() ? "Build failed." : progress.errorMessage;
        if (!message.empty() && message.back() != '.') message += ".";
        // the exporter's message names its first error already (Exporter::failBuild); an attempt it retried is no cause
        if (progress.errors.empty()) message += r.diagnostics.errorSummary();
        for (const BuildFallback& f : r.result.fallbacks) {
            if (f.step == "engine_library") message += " (Before this, the prebuilt engine library was not used: " + f.reason + "; the engine was built from source.)";
        }
        result["step"] = progress.currentStep;
        r.job->fail(message, result);
    }
    std::lock_guard<std::mutex> lock(manager().mutex);
    manager().lastBuild = r.job->toJson(0);
}

void watchRun(std::shared_ptr<BuildRun> run) {
    BuildRun& r = *run;
    auto drainLogs = [&r]() {
        while (true) {
            const std::vector<LogEntry> entries = Out::getLogsSince(r.logCursor, 1000);
            for (const LogEntry& entry : entries) {
                r.logCursor = entry.id;
                consumeLog(r, entry);
            }
            if (entries.size() < 1000) break;
        }
        if (r.logFile) r.logFile.flush();   // so the log file can be followed while it builds
    };

    ExportProgress progress;
    while (true) {
        drainLogs();
        {
            std::lock_guard<std::mutex> lock(r.mutex);
            progress = r.exporter->getProgress();
        }
        std::string step = progress.currentStep;
        if (!progress.detailLine.empty() && progress.detailLine.size() < 160) step += " " + stripAnsi(progress.detailLine);
        r.job->setProgress(progress.overallProgress, step);
        r.diagnostics.dropUpTo(progress.abandonedLogId);
        if (progress.finished || progress.failed) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
    }
    // the last lines (Out::info "Build completed", the error) are logged right after the flags
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    drainLogs();

    r.worker.wait();
    {
        // joins the export thread, which has returned
        std::lock_guard<std::mutex> lock(r.mutex);
        if (r.exporter) r.result = r.exporter->getResult();
        if (r.exporter) r.producedExecutable = r.exporter->getProducedExecutable();
        r.exporter.reset();
    }
    // Build And Run on a device: install or patch and launch, inside the build's job (D5)
    if (r.deploy && progress.finished && !progress.failed && !r.job->cancelRequested()) {
        builddevice::deploy(*r.deploy, r.projectPath, r.result, r.config, [&r](const std::string& step) { r.job->setProgress(0.99, step); });
    }
    finishRun(run, progress);
    if (r.logFile) r.logFile.close();
    std::lock_guard<std::mutex> lock(manager().mutex);
    if (manager().active == run) manager().active.reset();
}

// Starts the watcher; the export (or the shader worker) must have started
void startRun(const std::shared_ptr<BuildRun>& run) {
    run->job->setCancelHandler([weak = std::weak_ptr<BuildRun>(run)]() {
        if (auto r = weak.lock()) {
            std::lock_guard<std::mutex> lock(r->mutex);
            if (r->exporter) r->exporter->cancelExport();
        }
    });
    // The watcher polls the exporter (on the process channel) until it ends. It has a channel
    // of its own: on the process channel it could hold the slot the export it waits for needs.
    static jobs::JobChannel* watchChannel = new jobs::JobChannel("build-watch", 2);
    jobs::SubmitOptions options;
    options.name = "build-watch";
    watchChannel->submit([run]() { watchRun(run); }, options);
}

bool openRunLog(BuildRun& run, Project* project) {
    const fs::path dir = project->getProjectInternalPath() / "logs";
    run.logPath = dir / ("build-" + run.job->id() + ".log");
    return run.logFile.open(project->getProjectPath(), run.logPath);
}

// The editor-owned folders a build writes (the internal folder, every link in it at any depth, an
// output folder inside the project) must stay inside the project once links are resolved: CMake and
// the exporter write there with their own writers, so this is checked up front ("" when fine, else
// the refusal). An output folder outside the project was let through by outputDirRefusal (the
// export folder the user chose, or the user's default export location).
std::string buildFoldersEscape(Project* project, const std::vector<fs::path>& outputs) {
    if (const std::string escape = McpRefs::internalFoldersEscape(project); !escape.empty()) return escape;
    for (const fs::path& dir : outputs) {
        if (dir.empty()) continue;
        const fs::path rel = dir.lexically_normal().lexically_relative(project->getProjectPath().lexically_normal());
        if (rel.empty() || *rel.begin() == "..") continue;   // outside the project: outputDirRefusal's job
        if (const std::string escape = McpRefs::writeEscape(project, dir); !escape.empty()) return escape;
    }
    return std::string();
}

ToolResult buildResult(const McpJob& job) {
    Json data = job.toJson(job.status() == JobStatus::Succeeded ? 5 : 30);
    std::string text = job.title() + ": " + jobStatusName(job.status()) + " - " + job.message();
    if (job.status() == JobStatus::Failed) {
        const Json result = job.result();
        if (result.contains("errors") && !result["errors"].empty()) {
            text += "\nErrors:";
            size_t shown = 0;
            for (const Json& e : result["errors"]) {
                if (++shown > 10) break;
                text += "\n  " + (e["file"].get<std::string>().empty() ? std::string()
                                    : e["file"].get<std::string>() + ":" + std::to_string(e["line"].get<int>()) + ": ") +
                        e["message"].get<std::string>();
            }
        } else {
            text += "\nLast log lines are in log_tail; the whole log in result.log_file.";
        }
        return ToolResult::error(text, data);
    }
    if (job.status() == JobStatus::Cancelled) return ToolResult::error(text, data);
    // where a client shows it: structuredContent's own next
    if (data.contains("result") && data["result"].is_object() && data["result"].contains("next")) {
        data["next"] = data["result"]["next"];
        data["result"].erase("next");
    }
    return ToolResult::success(text, data);
}

bool busy(const CallPtr& call) {
    std::lock_guard<std::mutex> lock(manager().mutex);
    // a finished job's watcher clears active just after it: its caller may already have the result
    if (manager().active && manager().active->job->status() == JobStatus::Running) {
        call->fail("A build is already running (job " + manager().active->job->id() + "). Wait for it with get_job or stop it with cancel_job.",
                   manager().active->job->toJson(5));
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ build_project

void buildProjectTool(const CallPtr& call) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const Json& args = call->args();

    if (ctx.isPlaying()) {
        call->fail("Stop Play mode first: a build cooks the scenes as edited, not as playing.");
        return;
    }
    if (busy(call)) return;

    // ---- run_device / patch (R22): Build And Run on a device
    const std::string runDevice = args.contains("run_device") && args["run_device"].is_string() ? args["run_device"].get<std::string>() : "";
    std::optional<bool> patchArg;
    if (args.contains("patch") && args["patch"].is_boolean()) patchArg = args["patch"].get<bool>();
    if (patchArg && runDevice.empty()) {
        call->fail("patch needs run_device: Patch And Run pushes the content to a device (get_build_info devices:true lists them).");
        return;
    }

    // ---- mode: omitted, the project's default platform (Project::defaultBuildPlatform: this computer's
    // when it is a target), or the platform named
    const bool platformGiven = args.contains("platform") && args["platform"].is_string();
    const BuildPlatform defaultPlatform = project->defaultBuildPlatform();
    const std::string modeText = args.contains("mode") && args["mode"].is_string() ? lowerText(args["mode"].get<std::string>())
                               : platformGiven || defaultPlatform != hostBuildPlatform() ? "player" : "desktop";
    ExportMode mode;
    // desktop and web are player builds for this computer and for the web (S30 R32)
    BuildPlatform platform = hostBuildPlatform();
    if (modeText == "source" || modeText == "source_code" || modeText == "sourcecode") mode = ExportMode::SourceCode;
    else if (modeText == "player" || modeText == "desktop" || modeText == "web") {
        mode = ExportMode::Player;
        if (modeText == "web") platform = BuildPlatform::Web;
        if (modeText == "player") platform = defaultPlatform;
        if (modeText == "player" && platformGiven &&
            !parseBuildPlatform(lowerText(args["platform"].get<std::string>()), platform)) {
            call->fail("platform must be windows, macos, linux, android, ios or web.");
            return;
        }
    } else {
        call->fail("mode must be player (a game for platform: windows, macos, linux, android, ios or web), desktop (this computer), "
                   "web, or source (the C++ source project, for any platform).");
        return;
    }

    // ---- Build Profile (R23): its platform, Graphics API, Development Build and output folder
    BuildProfile profile;
    const bool profileGiven = args.contains("profile") && args["profile"].is_string() && !args["profile"].get<std::string>().empty();
    if (profileGiven) {
        std::string profileError;
        if (!buildprofiles::load(project->getProjectPath(), args["profile"].get<std::string>(), profile, profileError)) {
            call->fail(profileError + ".");
            return;
        }
        const std::string profilePlatform = buildPlatformName(profile.platform);
        if (mode != ExportMode::Player || (modeText == "web" && profile.platform != BuildPlatform::Web)) {
            call->fail("Build Profile '" + profile.name + "' builds a " + profilePlatform + " player: drop mode (the profile supplies it).");
            return;
        }
        if (platformGiven && lowerText(args["platform"].get<std::string>()) != profilePlatform) {
            call->fail("platform " + lowerText(args["platform"].get<std::string>()) + " differs from Build Profile '" + profile.name + "', which builds for " +
                       profilePlatform + ": drop platform, or change the profile (edit_build_profile).");
            return;
        }
        if (args.contains("development") && profile.development && args.value("development", false) != *profile.development) {
            call->fail(std::string("development differs from Build Profile '") + profile.name + "' (Development Build " +
                       (*profile.development ? "on" : "off") + "): drop development, or change the profile (edit_build_profile).");
            return;
        }
        if (args.contains("graphics_api") && args["graphics_api"].is_string() && !profile.backend.empty() &&
            normalizeBackend(args["graphics_api"].get<std::string>()) != normalizeBackend(profile.backend)) {
            call->fail("graphics_api differs from Build Profile '" + profile.name + "' (" + normalizeBackend(profile.backend) +
                       "): drop graphics_api, or change the profile (edit_build_profile).");
            return;
        }
        const std::vector<std::string> findings = validateProfile(*project, profile);
        if (!findings.empty()) {
            call->fail("Build Profile '" + profile.name + "': " + findings.front() + ".");
            return;
        }
        platform = profile.platform;
    }

    if (!runDevice.empty() && mode != ExportMode::Player) {
        call->fail("run_device runs a game: build mode player, desktop or web (a source export has nothing to run).");
        return;
    }

    // ---- content bundles (R14, R43, R44): bundle exports bundles for the platform instead of a game
    const std::string bundleArg = args.contains("bundle") && args["bundle"].is_string() ? args["bundle"].get<std::string>() : std::string();
    std::string bundleName;
    if (!bundleArg.empty()) {
        if (mode != ExportMode::Player) {
            call->fail("bundle exports .jbundle files for a platform: drop mode source (use platform, or no mode for the default platform).");
            return;
        }
        if (!runDevice.empty()) {
            call->fail("A bundle is not a game: drop run_device. Build the game, then run_build bundles puts the .jbundle files in its data://bundles/.");
            return;
        }
        // the files as they are now: an edit outside the editor counts
        bundles::touch();
        const BundleRegistry registry(*project);
        if (lowerText(bundleArg) == "all") {
            bundleName = "all";
        } else if (bundleArg == BundleDefinition::BASE) {
            bundleName = BundleDefinition::BASE;
        } else if (const BundleEntry* entry = bundles::find(registry.entries(), bundleArg)) {
            bundleName = entry->name;
        } else {
            std::string names;
            for (const std::string& name : registry.names()) names += (names.empty() ? "" : ", ") + name;
            call->fail("No bundle '" + bundleArg + "': the project has " + names + " (edit_bundle create makes one; all exports every one).");
            return;
        }
        // what stops the export, each naming its fix (the closure's own checks run in the export)
        const std::vector<BundleFinding> findings = bundleName == "all" ? registry.validate() : registry.validate(bundleName);
        if (!findings.empty()) {
            std::string text;
            for (const BundleFinding& finding : findings) text += (text.empty() ? "" : "; ") + finding.message;
            call->fail("Cannot export: " + text + ".");
            return;
        }
        if (!bundlepanel::signing(*project).hasKey) {
            call->fail("No signing key: bundles cannot be exported. Only a person can make one: Build Settings > Bundles > Signing > Create "
                       "Key (the secret key file stays outside the project), or start the editor with JASPER_BUNDLE_SIGNING_KEY naming an "
                       "existing secret key file. Ask the user.");
            return;
        }
    }

    // ---- scenes
    bool hasSavedScene = false;
    for (const SceneProject& scene : project->getScenes()) hasSavedScene = hasSavedScene || (!scene.filepath.empty() && scene.inBuild);
    if (!hasSavedScene) {
        std::string open;
        for (const uint32_t id : project->getOpenScenesNotInBuild()) {
            open += std::string(open.empty() ? "" : ", ") + "\"" + project->getScene(id)->name + "\"";
        }
        call->fail("No saved scene is in the build: edit_build_scenes add puts one in" +
                   (open.empty() ? std::string() : " (open, not in it: " + open + ")") + "; save_project saves untitled scenes.");
        return;
    }

    ExportConfig config;
    config.mode = mode;
    config.assetsDir = project->getAssetsPath();
    config.luaDir = project->getLuaPath();
    config.packNativeResources = project->shouldPackNativeResources();
    config.allowMissingAssets = args.value("allow_missing_assets", false);
    std::string error;

    uint32_t startScene = project->getStartSceneId();
    if (args.contains("start_scene") && !args["start_scene"].is_null()) {
        SceneProject* scene = McpRefs::resolveScene(project, args["start_scene"], error);
        if (!scene) {
            call->fail("start_scene: " + error);
            return;
        }
        if (scene->filepath.empty()) {
            call->fail("start_scene \"" + scene->name + "\" is untitled: save it first.");
            return;
        }
        if (!scene->inBuild) {
            call->fail("start_scene \"" + scene->name + "\" is not in the build: edit_build_scenes add puts it in.");
            return;
        }
        startScene = scene->id;
    }
    const SceneProject* start = project->getScene(startScene);
    if (!start || start->filepath.empty() || !start->inBuild) {
        startScene = NULL_PROJECT_SCENE;
        for (const SceneProject& scene : project->getScenes()) {
            if (!scene.filepath.empty() && scene.inBuild) {
                startScene = scene.id;
                break;
            }
        }
    }
    config.startSceneId = startScene;
    bool projectDirty = project->getStartSceneId() != startScene;
    project->setStartSceneId(startScene);

    // ---- output directory
    fs::path outputDir;
    if (args.contains("output_dir") && args["output_dir"].is_string() && !args["output_dir"].get<std::string>().empty()) {
        outputDir = FileUtils::pathFromUtf8(args["output_dir"].get<std::string>());
        if (!outputDir.is_absolute()) {
            call->fail("output_dir must be an absolute directory outside the project.");
            return;
        }
    } else if (profileGiven && !profile.outputDir.empty()) {
        outputDir = FileUtils::pathFromUtf8(profile.outputDir);
        if (outputDir.is_relative()) outputDir = project->getProjectPath() / outputDir;
    } else {
        outputDir = buildDefaultDir(project, mode, platform);
        // beside the game's folder, which a build of the game replaces whole
        if (!bundleName.empty()) outputDir = bundlepanel::outputDirFor(outputDir);
    }
    outputDir = outputDir.lexically_normal();
    if (outputDir.filename().empty()) outputDir = outputDir.parent_path();
    if (const std::string refusal = outputDirRefusal(project, outputDir, mode, platform, !bundleName.empty()); !refusal.empty()) {
        call->fail(refusal);
        return;
    }
    // the rule every front end shares (Build Settings, the CLI)
    if (const std::string refusal = Exporter::outputFolderRefusal(project, outputDir); !refusal.empty()) {
        call->fail(refusal);
        return;
    }
    const bool overwrite = args.value("overwrite", false);
    std::error_code ec;
    if (mode == ExportMode::SourceCode) {
        if (fs::exists(outputDir, ec) && !fs::is_empty(outputDir, ec) && !overwrite) {
            call->fail("output_dir " + FileUtils::pathToGenericUtf8(outputDir) + " is not empty: pass overwrite: true (files with the same "
                       "name are replaced; stale ones stay) or choose an empty directory.");
            return;
        }
        config.targetDir = outputDir;
        config.overwriteTarget = overwrite;
    } else {
        config.destinationDir = outputDir;
    }

    // ---- graphics APIs
    if (mode == ExportMode::SourceCode) {
        if (args.contains("backends") && !args["backends"].is_null()) {
            if (!McpValues::shaderBackendsFromJson(args["backends"], config.selectedBackends, error)) {
                call->fail("backends: " + error + ".");
                return;
            }
            auto& settings = project->getSourceCodeExportSettings();
            projectDirty = projectDirty || !settings.graphicBackendsConfigured || settings.graphicBackends != config.selectedBackends;
            settings.graphicBackends = config.selectedBackends;
            settings.graphicBackendsConfigured = true;
        } else if (args.contains("platform") && args["platform"].is_string()) {
            if (!platformBackends(lowerText(args["platform"].get<std::string>()), config.selectedBackends)) {
                call->fail("platform must be windows, macos, linux, android, ios or web (or pass backends).");
                return;
            }
        } else if (project->getSourceCodeExportSettings().graphicBackendsConfigured &&
                   !project->getSourceCodeExportSettings().graphicBackends.empty()) {
            config.selectedBackends = project->getSourceCodeExportSettings().graphicBackends;
        } else {
            config.selectedBackends = targetPlatformsBackends(project);
        }
    } else if (mode == ExportMode::Player) {
        config.platform = platform;
        const std::vector<std::string> backends = jasperengine::editor::platformBackends(platform);
        std::string backend;
        if (platform == hostBuildPlatform()) {
            // this computer's player remembers its API as the Desktop build did
            const auto& settings = project->getDesktopExportSettings();
            if (settings.graphicBackendConfigured) backend = normalizeBackend(Exporter::getCMakeGraphicBackend(settings.graphicBackend));
        }
        if (args.contains("graphics_api") && args["graphics_api"].is_string()) {
            backend = normalizeBackend(args["graphics_api"].get<std::string>());
            if (backend.empty() || std::find(backends.begin(), backends.end(), backend) == backends.end()) {
                std::string valid;
                for (const std::string& b : backends)
                    valid += " " + (b == "glcore" ? std::string("opengl") : b == "gles3" ? std::string("opengles") : b == "metal" &&
                                    platform == BuildPlatform::MacOS ? std::string("metal-macos") : b);
                call->fail("graphics_api for " + std::string(buildPlatformName(platform)) + " is one of:" + valid + ".");
                return;
            }
            ShaderBackend shaderBackend = shaderBackendOf(platform, backend);
            if (platform == hostBuildPlatform()) {
                auto& desktop = project->getDesktopExportSettings();
                projectDirty = projectDirty || !desktop.graphicBackendConfigured || desktop.graphicBackend != shaderBackend;
                desktop.graphicBackend = shaderBackend;
                desktop.graphicBackendConfigured = true;
            }
        }
        if (profileGiven && !profile.backend.empty()) backend = normalizeBackend(profile.backend);
        if (backend.empty() || std::find(backends.begin(), backends.end(), backend) == backends.end()) backend = backends.front();
        config.graphicBackend = backend;
        config.selectedBackends = {shaderBackendOf(platform, backend)};
        const std::string method = lowerText(args.value("method", "auto"));
        if (!parseBuildMethod(method, config.method)) {
            call->fail("method must be auto (the project's choice), prebuilt or compile.");
            return;
        }
        config.developmentBuild = profileGiven && profile.development ? *profile.development : args.value("development", false);
        if (profileGiven) config.buildProfile = profile.name;
        // the project's package format (Project Settings > Android), unless the call names one
        const std::string format = lowerText(args.value("android_format", project->getAndroidProjectSettings().packageFormat));
        if (!parseAndroidFormat(format, config.androidFormat)) {
            call->fail("android_format must be aab (Google Play: one ABI per device), apk-per-abi or apk (one universal APK).");
            return;
        }
        config.iosSimulator = args.value("ios_simulator", false);
        config.bundle = bundleName;
    } else {
        ShaderBackend backend = ShaderBackend::GLES3;
        if (mode == ExportMode::Desktop) {
            const std::vector<ShaderBackend> host = desktopBackends();
            const auto& settings = project->getDesktopExportSettings();
            backend = settings.graphicBackendConfigured &&
                      std::find(host.begin(), host.end(), settings.graphicBackend) != host.end()
                ? settings.graphicBackend : host.front();
            if (args.contains("graphics_api") && args["graphics_api"].is_string()) {
                ShaderBackend wanted;
                if (!ShaderPool::parseShaderBackend(args["graphics_api"].get<std::string>(), wanted) ||
                    std::find(host.begin(), host.end(), wanted) == host.end()) {
                    std::string valid;
                    for (ShaderBackend b : host) valid += " " + backendToken(b);
                    call->fail("graphics_api for a Desktop player on " + std::string(hostPlatformName()) + " is one of:" + valid + ".");
                    return;
                }
                backend = wanted;
                auto& desktop = project->getDesktopExportSettings();
                projectDirty = projectDirty || !desktop.graphicBackendConfigured || desktop.graphicBackend != backend;
                desktop.graphicBackend = backend;
                desktop.graphicBackendConfigured = true;
            }
        } else if (args.contains("graphics_api") && args["graphics_api"].is_string() &&
                   lowerText(args["graphics_api"].get<std::string>()) != "opengles") {
            call->fail("Web players use opengles (WebGL 2).");
            return;
        }
        config.selectedBackends.insert(backend);
        config.graphicBackend = Exporter::getCMakeGraphicBackend(backend);
    }

    // ---- toolchain
    const fs::path projectFile = project->getProjectPath() / "project.yaml";
    if (mode != ExportMode::SourceCode) {
        const std::string buildType = args.value("build_type", "Release");
        static const std::set<std::string> buildTypes = {"Release", "Debug", "RelWithDebInfo", "MinSizeRel"};
        if (!buildTypes.count(buildType)) {
            call->fail("build_type must be Release, Debug, RelWithDebInfo or MinSizeRel.");
            return;
        }
        config.buildType = buildType;
    }
    if (mode == ExportMode::Player) {
        const LocalBuildSettings build = AppSettings::getBuildSettings(projectFile);
        config.cmakeCCompiler = build.cCompiler;
        config.cmakeCxxCompiler = build.cxxCompiler;
        config.cmakeGenerator = build.generator;
        config.buildJobs = build.buildJobs;
        config.emsdkPath = AppSettings::getEmsdkPath();
        // Android signing: the environment's (never stored, never an argument)
        if (const char* value = std::getenv("JASPER_ANDROID_KS_PASS")) config.keystorePassword = value;
        if (const char* value = std::getenv("JASPER_ANDROID_KEY_PASS")) config.keyPassword = value;
    } else if (mode == ExportMode::Desktop) {
        const std::string missing = Generator::checkBuildTools();
        if (!missing.empty()) {
            call->fail("Missing build tools for a Desktop player:\n" + missing +
                       "Install them, or export mode source and build it elsewhere.");
            return;
        }
        const LocalBuildSettings build = AppSettings::getBuildSettings(projectFile);
        config.cmakeCCompiler = build.cCompiler;
        config.cmakeCxxCompiler = build.cxxCompiler;
        config.cmakeGenerator = build.generator;
        config.buildJobs = build.buildJobs;
    } else if (mode == ExportMode::Web) {
        config.emsdkPath = AppSettings::getEmsdkPath();
        const EmsdkInfo emsdk = Exporter::detectEmsdk(config.emsdkPath);
        if (!emsdk.found) {
            call->fail("Emscripten SDK not found: the user sets it in Edit > Preferences > External Tools (preferences.emsdk_path "
                       "is read-only over MCP), or sets EMSDK / puts emcc on PATH before starting the editor. Or export mode source.");
            return;
        }
        std::string refusal = Exporter::webBuildRefusal(
            {project->getProjectPath(), Exporter::buildCacheDirFor(project, ExportMode::Web), outputDir});
        if (refusal.empty()) refusal = Exporter::webTreeRefusal(Exporter::webSourceRoots(project));
        if (!refusal.empty()) {
            call->fail(refusal + ".");
            return;
        }
    }

    // ---- build jobs, for every mode that compiles (player, desktop and web are all Player builds):
    // the argument, else the preference read above (0: automatic)
    if (mode != ExportMode::SourceCode) {
        if (args.contains("build_jobs") && args["build_jobs"].is_number_integer()) {
            const long long jobs = args["build_jobs"].get<long long>();
            if (jobs < 0 || jobs > 1024) {
                call->fail("build_jobs must be 0 (automatic) to 1024.");
                return;
            }
            config.buildJobs = static_cast<unsigned int>(jobs);
        }
        const std::string jobsText = config.buildJobs ? std::to_string(config.buildJobs)
                                   : "automatic (" + std::to_string(Generator::getAutomaticParallelBuildJobs()) + ")";
        Out::info("MCP: build jobs %s", jobsText.c_str());
    }

    // ---- shaders: Build Settings > Shaders, one project undo step (ShaderOverridesCmd, saves project.yaml)
    if (args.contains("shaders") && args["shaders"].is_object()) {
        ShaderOverrides next = project->getShaderOverrides();
        std::string shaderError;
        if (!editShaderOverrides(args["shaders"], next, shaderError) || !commitShaderOverrides(project, next, shaderError)) {
            call->fail(shaderError);
            return;
        }
    }
    const ShaderOverrides& overrides = project->getShaderOverrides();
    config.shaderAdditions = overrides.additions;
    config.shaderExclusions = overrides.exclusions;

    if (projectDirty && !project->saveProjectFile()) {
        call->fail("Could not write the project file (see the console).");
        return;
    }
    // (an agent's output folder is not saved as the project's export folder: only the user picks that)
    (void)projectFile;

    // ---- start
    if (const std::string escape = buildFoldersEscape(project, {config.targetDir, config.destinationDir}); !escape.empty()) {
        call->fail(escape);
        return;
    }
    // Build And Run on a device (R22): the device is probed off the main thread, then the build starts
    auto startBuild = [call, project, mode, platform, outputDir](ExportConfig config, std::shared_ptr<builddevice::BuildDeploy> deploy) {
        const Json& args = call->args();
        if (busy(call)) return;
        const std::string playerLabel = !config.bundle.empty() ? "Export bundle " + config.bundle + " for " + buildPlatformName(platform)
                                                               : std::string(config.contentOnly ? "Patch " : "Build ") + buildPlatformName(platform);
        const char* modeLabel = mode == ExportMode::SourceCode ? "Export source" : mode == ExportMode::Desktop ? "Build Desktop player"
                              : mode == ExportMode::Player ? playerLabel.c_str() : "Build Web player";
        auto run = std::make_shared<BuildRun>();
        run->job = call->ctx().jobs().create("build", std::string(modeLabel) + (mode == ExportMode::SourceCode ? "" : " (" + config.buildType + ")"),
                                     JobBusy::Export);
        run->mode = mode;
        run->config = config;
        run->deploy = deploy;
        run->projectPath = project->getProjectPath();
        if (mode == ExportMode::Player && !project->isTargetPlatform(platform)) {
            std::string targets;
            for (const std::string& name : targetPlatformNames(project)) targets += (targets.empty() ? "" : ", ") + name;
            run->next = std::string(buildPlatformName(platform)) + " is not a target (player.target_platforms: " + targets + ")";
        }
        run->executableName = executableName(project);
        run->exporter = std::make_unique<Exporter>();
        run->logCursor = Out::lastLogId();
        openRunLog(*run, project);
        {
            std::lock_guard<std::mutex> lock(manager().mutex);
            manager().active = run;
        }
        estimateBuildJob(*run, project);
        Out::info("MCP: %s to %s", modeLabel, FileUtils::pathToUtf8(outputDir).c_str());
        run->exporter->startExport(project, config);
        startRun(run);

        replyWhenJobDone(call, run->job, args.value("wait", true), args.value("timeout_seconds", 120.0), buildResult);
    };
    if (!runDevice.empty()) {
        builddevice::resolve(call, project, config, runDevice, patchArg, [startBuild, config](std::shared_ptr<builddevice::BuildDeploy> deploy) {
            ExportConfig deviceConfig = config;
            deviceConfig.contentOnly = deploy->patch;
            deviceConfig.androidRunAbi = deploy->patch ? std::string() : deploy->androidAbi;
            // the simulator .app is what a simulator runs (R3)
            if (deviceConfig.platform == BuildPlatform::IOS) deviceConfig.iosSimulator = true;
            startBuild(deviceConfig, deploy);
        });
        return;
    }
    startBuild(config, nullptr);
}

// ------------------------------------------------------------------ the shader list (S64)

// What the build tools may read of closed scenes before they answer: more than about a second
// becomes a job (docs/mcp/conventions.md). A big file is one load past that by itself.
ShaderListLimit answerLimit(const Project* project) {
    ShaderListLimit limit;
    limit.maxMillis = 800;
    limit.maxFileBytes = 4 * 1024 * 1024;
    // JASPER_SHADER_LIST_SYNC_MS: the tests' way to see the job on a scene of any size
    if (const char* env = std::getenv("JASPER_SHADER_LIST_SYNC_MS"); env && *env) {
        limit.maxMillis = std::atoll(env);
    }
    // Play draws, and an export's worker reads the project
    if (project->isAnyScenePlaying() || project->isGeneratedExportRunning()) limit.maxScenes = 0;
    return limit;
}

Json unreadableScenesJson(const ShaderListStatus& status) {
    Json scenes = Json::array();
    for (const UnreadableScene& scene : status.unreadableScenes) {
        scenes.push_back({{"scene", scene.name}, {"path", scene.path}, {"error", scene.error}});
    }
    return scenes;
}

// Reads what is stale of the closed scenes on the main thread, a scene a frame, then calls `done`
// there. A task posted again each time: the editor draws and answers calls in between.
struct ShaderListPump {
    Project* project = nullptr;
    JobPtr job;
    std::function<void(const ShaderListStatus&)> done;
    std::function<void()> cancelled;   // the job ended from outside (cancel_job)

    static void post(const std::shared_ptr<ShaderListPump>& pump) {
        getEditorHost().enqueueMainThreadTask([pump]() { step(pump); });
    }

    static void step(const std::shared_ptr<ShaderListPump>& pump) {
        if (pump->job->finished()) {
            if (pump->cancelled) pump->cancelled();
            return;
        }
        if (pump->project->isGeneratedExportRunning()) {
            post(pump);
            return;
        }
        try {
            ShaderListLimit oneScene;
            oneScene.maxScenes = 1;
            const ShaderListStatus status = pump->project->refreshClosedSceneShaderKeys(oneScene);
            if (status.complete()) {
                pump->done(status);
                return;
            }
            pump->job->setProgress(-1.0, "Reading closed scenes for their shaders, " + std::to_string(status.pendingScenes.size()) + " left");
            post(pump);
        } catch (const std::exception& e) {
            pump->job->fail(std::string("Reading closed scenes for their shaders: ") + e.what());
            if (pump->cancelled) pump->cancelled();
        }
    }
};

// get_build_info: the job that finishes the list, one at a time
JobPtr shaderListJob(McpContext& ctx, Project* project) {
    std::lock_guard<std::mutex> lock(manager().mutex);
    if (manager().shaderList && !manager().shaderList->finished()) return manager().shaderList;
    JobPtr job = ctx.jobs().create("shader_list", "Read the closed scenes' shaders");
    manager().shaderList = job;
    auto pump = std::make_shared<ShaderListPump>();
    pump->project = project;
    pump->job = job;
    pump->done = [job](const ShaderListStatus& status) {
        job->succeed("The shader list is complete: get_build_info answers now.", {{"unreadable_scenes", unreadableScenesJson(status)}});
    };
    ShaderListPump::post(pump);
    return job;
}

// ------------------------------------------------------------------ generate_shaders

// Starts the shader build of a run whose list is known
void startShaderRun(const std::shared_ptr<BuildRun>& run, Project* project, const std::set<ShaderKey>& keys) {
    run->config.selectedShaderKeys = keys;
    // Shader generation runs the exporter on the calling thread: a process-channel job, not the
    // main thread. The project only gives the sources of its custom shaders (no scene saving), so
    // it never waits for the main thread.
    Exporter* exporter = run->exporter.get();
    jobs::SubmitOptions options;
    options.name = "generate-shaders";
    run->worker = jobs::system().processChannel().submit([exporter, project, config = run->config]() { exporter->generateShaders(config, project); }, options);
    startRun(run);
}

void endShaderRunEarly(const std::shared_ptr<BuildRun>& run) {
    if (run->logFile) run->logFile.close();
    std::lock_guard<std::mutex> lock(manager().mutex);
    if (manager().active == run) manager().active.reset();
}

void generateShadersTool(const CallPtr& call) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const Json& args = call->args();
    if (busy(call)) return;

    const std::string target = args.value("output_dir", "");
    if (target.empty() || !FileUtils::pathFromUtf8(target).is_absolute()) {
        call->fail("output_dir is required: an absolute directory for the generated shaders.");
        return;
    }
    ExportConfig config;
    config.targetDir = FileUtils::pathFromUtf8(target).lexically_normal();
    if (const std::string refusal = outputDirRefusal(project, config.targetDir, ExportMode::Desktop, hostBuildPlatform()); !refusal.empty()) {
        call->fail(refusal);
        return;
    }
    std::string error;
    if (!McpValues::shaderBackendsFromJson(args.contains("backends") ? args["backends"] : Json("all"), config.selectedBackends, error)) {
        call->fail("backends: " + error + ".");
        return;
    }
    const std::string format = lowerText(args.value("format", "header"));
    if (format == "header") config.shaderOutputFormat = ShaderOutputFormat::Header;
    else if (format == "binary") config.shaderOutputFormat = ShaderOutputFormat::Binary;
    else if (format == "json") config.shaderOutputFormat = ShaderOutputFormat::Json;
    else {
        call->fail("format must be header, binary or json.");
        return;
    }

    std::set<ShaderKey> keys;
    ShaderListStatus list;
    const auto projectKeys = [project]() {
        const ShaderOverrides& overrides = project->getShaderOverrides();
        std::set<ShaderKey> sceneKeys;
        project->collectBuildShaderKeys(sceneKeys);
        return project->finishBuildShaderKeys(sceneKeys, overrides.additions, overrides.exclusions);
    };
    if (args.contains("shaders") && args["shaders"].is_array() && !args["shaders"].empty()) {
        for (const Json& item : args["shaders"]) {
            std::vector<ShaderKey> parsed;
            if (!parseShaderKeys(item, parsed)) {
                call->fail("Bad shader key " + item.dump() + ": use the key strings get_build_info lists (\"0x...\") or a spec "
                           "(\"uieffect/<name>[:Flt]\").");
                return;
            }
            for (ShaderKey key : parsed) keys.insert(ShaderPool::normalizeKey(key));
        }
    } else {
        list = project->refreshClosedSceneShaderKeys(answerLimit(project));
        if (list.complete()) keys = projectKeys();
    }
    if (list.complete() && keys.empty()) {
        call->fail("No shaders to generate: the scenes need none yet (add GameObjects that render), or pass shaders.");
        return;
    }
    if (const std::string escape = buildFoldersEscape(project, {config.targetDir, config.destinationDir}); !escape.empty()) {
        call->fail(escape);
        return;
    }

    auto run = std::make_shared<BuildRun>();
    run->job = ctx.jobs().create("shaders", list.complete() ? "Generate " + std::to_string(keys.size()) + " shader(s)" : std::string("Generate the project's shaders"));
    run->shadersOnly = true;
    run->config = config;
    run->projectPath = project->getProjectPath();
    run->exporter = std::make_unique<Exporter>();
    run->logCursor = Out::lastLogId();
    run->unreadableScenes = unreadableScenesJson(list);
    openRunLog(*run, project);
    {
        std::lock_guard<std::mutex> lock(manager().mutex);
        manager().active = run;
    }
    if (list.complete()) {
        startShaderRun(run, project, keys);
    } else {
        // the rest of the list first, then the build it names
        auto pump = std::make_shared<ShaderListPump>();
        pump->project = project;
        pump->job = run->job;
        pump->cancelled = [run]() { endShaderRunEarly(run); };
        pump->done = [run, project, projectKeys](const ShaderListStatus& status) {
            const std::set<ShaderKey> finished = projectKeys();
            if (finished.empty()) {
                run->job->fail("No shaders to generate: the scenes need none yet (add GameObjects that render), or pass shaders.");
                endShaderRunEarly(run);
                return;
            }
            run->unreadableScenes = unreadableScenesJson(status);
            startShaderRun(run, project, finished);
        };
        ShaderListPump::post(pump);
    }
    replyWhenJobDone(call, run->job, args.value("wait", true), args.value("timeout_seconds", 120.0), buildResult);
}

// ------------------------------------------------------------------ get_build_info

std::string joinReportWords(const std::vector<std::string>& words, const std::string& separator) {
    std::string out;
    for (const std::string& word : words) out += (out.empty() ? "" : separator) + word;
    return out;
}

// "+3.2 MB", "-12.0 KB"
std::string signedBytes(int64_t delta) {
    return (delta < 0 ? "-" : "+") + BuildReport::formatBytes((uint64_t)(delta < 0 ? -delta : delta));
}

Json reportFileItem(const BuildReportFile& file) {
    Json item = {{"path", file.path}, {"category", file.category}, {"bytes", file.bytes}};
    if (!file.source.empty()) item["source"] = file.source;
    return item;
}

// build-size-tools R33: the report, its comparison and why files ship; false with the error
bool buildReportInfo(Project* project, const Json& args, Json& data, std::string& text, std::vector<std::string>& next, std::string& error) {
    const fs::path projectPath = project->getProjectPath();
    const fs::path file = BuildReportHistory::resolve(projectPath, args.value("report", std::string("last")), error);
    if (file.empty()) return false;
    BuildReport report;
    if (!BuildReport::load(file, report, error)) return false;
    std::vector<std::string> ids;
    for (const BuildReportHistory::Entry& entry : BuildReportHistory::list(projectPath, report.platform)) ids.push_back(entry.id);
    const std::string name = report.id.empty() ? FileUtils::pathToGenericUtf8(file) : report.id;

    Json largest = Json::array();
    for (const BuildReportFile& item : report.largest) largest.push_back(reportFileItem(item));
    const std::vector<const BuildReportFile*> unreferenced = report.unreferenced();
    uint64_t unreferencedBytes = 0;
    Json unreferencedTop = Json::array();
    for (const BuildReportFile* item : unreferenced) {
        unreferencedBytes += item->bytes;
        if (unreferencedTop.size() < 10) unreferencedTop.push_back(reportFileItem(*item));
    }
    std::vector<BuildReportLeftOut> leftOut = report.leftOut;
    std::stable_sort(leftOut.begin(), leftOut.end(), [](const BuildReportLeftOut& a, const BuildReportLeftOut& b) { return a.bytes > b.bytes; });
    Json leftOutTop = Json::array();
    for (size_t i = 0; i < leftOut.size() && i < 10; i++)
        leftOutTop.push_back({{"source", leftOut[i].source}, {"reason", leftOut[i].reason}, {"bytes", leftOut[i].bytes}});
    Json budgets = Json::array();
    for (const BuildReportBudget& budget : report.budgets) {
        budgets.push_back({{"platform", budget.platform}, {"category", budget.category}, {"limit_bytes", budget.limitBytes},
                           {"bytes", budget.bytes}, {"over_bytes", budget.overBytes()}});
        if (!budget.overBytes()) continue;
        std::string files;
        int shown = 0;
        for (const BuildReportFile& item : report.largest) {
            if (shown == 3 || (budget.category != "total" && item.category != budget.category)) continue;
            files += (shown++ ? ", " : "") + (item.source.empty() ? item.path : item.source);
        }
        next.push_back(budget.category + " is " + signedBytes((int64_t)budget.overBytes()) + " over its " + BuildReport::formatBytes(budget.limitBytes) +
                       " budget: look at " + (files.empty() ? std::string("the Files tab") : files) +
                       " (referenced_by says why each ships)");
    }
    data["report"] = {{"id", report.id}, {"file", FileUtils::pathToGenericUtf8(file)}, {"platform", report.platform}, {"method", report.method},
                      {"created", report.created}, {"total_bytes", report.totalBytes}, {"categories", report.categories}, {"largest", largest},
                      {"unreferenced", {{"count", unreferenced.size()}, {"bytes", unreferencedBytes}, {"top", unreferencedTop}}},
                      {"left_out", {{"count", report.leftOut.size()}, {"bytes", report.leftOutBytes()}, {"top", leftOutTop}}},
                      {"budgets", budgets}, {"history", ids}};
    if (!report.reachability) data["report"]["reachability"] = nullptr;
    text = "Build Report " + report.platform + " " + name + ": " + BuildReport::formatBytes(report.totalBytes);
    // the audio cook's clips (Compression Format Vorbis): before and after bytes, and why the original shipped
    if (!report.audioCook.empty()) {
        Json rows = Json::array();
        uint64_t before = 0, after = 0;
        size_t cooked = 0, kept = 0, flipped = 0;
        for (const BuildReportAudioCook& row : report.audioCook) {
            before += row.beforeBytes;
            after += row.afterBytes;
            if (row.kept.empty()) cooked++;
            else kept++;
            if (row.loadBefore != row.loadAfter) flipped++;
            if (rows.size() >= 50) continue;
            Json item = {{"path", row.path}, {"platform", row.platform}, {"before_bytes", row.beforeBytes}, {"after_bytes", row.afterBytes},
                         {"rate", row.rate}, {"source_rate", row.sourceRate}, {"channels", row.channels}, {"source_channels", row.sourceChannels},
                         {"cached", row.cached}, {"load_before", row.loadBefore}, {"load_after", row.loadAfter}};
            if (!row.kept.empty()) item["kept"] = row.kept;
            if (!row.note.empty()) item["note"] = row.note;
            rows.push_back(item);
        }
        data["report"]["audio_cook"] = {{"cooked", cooked}, {"kept", kept}, {"before_bytes", before}, {"after_bytes", after},
                                        {"clips", rows}, {"truncated", report.audioCook.size() > 50}};
        text += "; audio cook: " + std::to_string(cooked) + " clip(s) re-encoded, " + std::to_string(kept) + " kept, " +
                BuildReport::formatBytes(before) + " -> " + BuildReport::formatBytes(after);
        if (kept) next.push_back("audio_cook rows with `kept` shipped their original bytes, and say why");
        if (flipped) next.push_back(std::to_string(flipped) + " cooked clip(s) change how Load Type Auto holds them (load_before, load_after): set load_type to keep it");
    }

    if (args.contains("compare_to")) {
        std::string against = args.value("compare_to", std::string());
        if (against == "previous") {
            against = BuildReportHistory::previous(projectPath, report);
            if (against.empty()) {
                error = "no earlier " + report.platform + " report in the history to compare " + name + " with (history: " +
                        (ids.empty() ? std::string("empty") : joinReportWords(ids, ", ")) + "); export again, or give compare_to a path";
                return false;
            }
        }
        const fs::path baseFile = BuildReportHistory::resolve(projectPath, against, error);
        if (baseFile.empty()) return false;
        BuildReport base;
        if (!BuildReport::load(baseFile, base, error, true)) return false;
        const BuildReportDiff diff = compareBuildReports(base, report);
        Json categories = Json::object();
        std::string parts;
        for (const auto& [category, sizes] : diff.categories) {
            const int64_t delta = (int64_t)sizes.second - (int64_t)sizes.first;
            categories[category] = {{"before", sizes.first}, {"after", sizes.second}, {"delta", delta}};
            if (delta == 0) continue;
            std::map<std::string, size_t> counts;
            for (const BuildReportChange& change : diff.changes)
                if (change.category == category) counts[change.change]++;
            std::string counted;
            for (const char* kind : {"grown", "added", "shrunk", "removed"})
                if (counts[kind]) counted += (counted.empty() ? "" : ", ") + std::to_string(counts[kind]) + " " + kind;
            parts += "; " + category + " " + signedBytes(delta) + (counted.empty() ? "" : " (" + counted + ")");
        }
        Json changes = Json::array();
        for (size_t i = 0; i < diff.changes.size() && i < 50; i++) {
            const BuildReportChange& change = diff.changes[i];
            changes.push_back({{"change", change.change}, {"key", change.key}, {"path", change.path}, {"category", change.category},
                               {"before", change.before}, {"after", change.after}, {"delta", change.delta}});
        }
        const int64_t total = (int64_t)diff.totalAfter - (int64_t)diff.totalBefore;
        data["comparison"] = {{"base", base.id.empty() ? FileUtils::pathToGenericUtf8(baseFile) : base.id}, {"categories", categories},
                              {"total", {{"before", diff.totalBefore}, {"after", diff.totalAfter}, {"delta", total}}},
                              {"changes", changes},
                              {"counts", {{"added", diff.added}, {"removed", diff.removed}, {"grown", diff.grown}, {"shrunk", diff.shrunk},
                                          {"unchanged", diff.unchanged}}},
                              {"partial", diff.partial}, {"platform_differs", diff.platformDiffers}, {"truncated", diff.changes.size() > 50}};
        text += " (" + signedBytes(total) + " vs " + (base.id.empty() ? FileUtils::pathToGenericUtf8(baseFile) : base.id) + ")" + parts;
        if (diff.partial) text += "; partial: the older report lists its 25 largest files only";
        if (diff.platformDiffers) text += "; the platforms differ (" + base.platform + " vs " + report.platform + ")";
    }

    if (args.contains("referenced_by")) {
        const Json& asked = args["referenced_by"];
        if (!asked.is_array() || asked.size() > 50) {
            error = "referenced_by must be a list of at most 50 build or asset paths";
            return false;
        }
        // R10: a report from before the walk answers from the index as the project is now
        const bool live = !report.reachability;
        if (live) {
            AssetIndex& index = project->getAssetIndex();
            if (!index.isReady()) {
                error = "this report has no Referenced By data and the asset index is still building: call again once Indexing ends";
                return false;
            }
            const std::string prefix = FileUtils::pathToGenericUtf8(project->getAssetsPath().lexically_relative(projectPath));
            const std::string assetsPrefix = prefix.empty() || prefix == "." ? std::string() : prefix + "/";
            std::vector<std::string> roots;
            for (const BuildReportFile& item : report.files)
                if (!item.asset.empty() && item.category == "scripts") roots.push_back(item.asset);
            std::sort(roots.begin(), roots.end());
            roots.insert(roots.begin(), reachAssetKey("project.yaml", assetsPrefix));
            report.reachability = computeReachability(reachEdgesOf(index, project->getAssetDatabase(), assetsPrefix), roots);
        }
        Json items = Json::array();
        bool askedUnreferenced = false;
        for (const Json& path : asked) {
            if (!path.is_string()) {
                error = "referenced_by must be a list of at most 50 build or asset paths";
                return false;
            }
            const BuildReportReferrers why = report.referencedBy(path.get<std::string>());
            Json chain = Json::array();
            for (const BuildReportStep& step : why.chain) {
                Json item = {{"asset", step.asset}, {"field", step.field}, {"kind", step.kind}};
                if (!step.object.empty()) item["object"] = step.object;
                chain.push_back(item);
            }
            Json item = {{"file", why.file}, {"asset", why.asset}, {"reason", why.reason}, {"chain", chain}, {"live", live}};
            if (why.reason == "unreferenced") {
                item["note"] = BuildReport::unreferencedNote();
                askedUnreferenced = true;
            }
            items.push_back(item);
        }
        data["referenced_by"] = items;
        if (askedUnreferenced)
            next.push_back(std::string("unreferenced: ") + BuildReport::unreferencedNote() + "; delete it, or keep it if a script loads it by a computed path");
        if (live) text += "; Referenced By as the project is now, not as it was built";
    }
    text += ".";
    return true;
}

void getBuildInfoTool(const CallPtr& call) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const Json& args = call->args();
    const fs::path projectFile = project->getProjectPath() / "project.yaml";

    Json data;
    data["host_platform"] = hostPlatformName();

    const std::string missing = Generator::checkBuildTools();
    const LocalBuildSettings kit = AppSettings::getBuildSettings(projectFile);
    Json desktopApis = Json::array();
    for (ShaderBackend b : desktopBackends()) desktopApis.push_back(backendToken(b));
    const auto& desktopSettings = project->getDesktopExportSettings();
    data["desktop"] = {
        {"available", missing.empty()},
        {"missing_tools", missing},
        {"graphics_apis", desktopApis},
        {"graphics_api", backendToken(desktopSettings.graphicBackendConfigured ? desktopSettings.graphicBackend : desktopBackends().front())},
        {"executable_name", executableName(project)},
        {"kit", {{"c_compiler", kit.cCompiler}, {"cxx_compiler", kit.cxxCompiler}, {"generator", kit.generator},
                 {"build_jobs", kit.buildJobs}, {"automatic_jobs", Generator::getAutomaticParallelBuildJobs()}}},
        {"output_dir", FileUtils::pathToGenericUtf8(defaultOutputDir(project, ExportMode::Desktop))}
    };
    // Play's own check (on Windows a kit compatible with this editor), not the export's
    {
        CMakeKit scriptKit;
        const std::string scriptMissing = ProjectChecks::checkCppToolchain(kit, scriptKit);
        data["cpp_scripts"] = {{"can_build", scriptMissing.empty()}, {"missing_tools", scriptMissing},
                               {"kit", {{"c_compiler", scriptKit.cCompiler}, {"cxx_compiler", scriptKit.cxxCompiler},
                                        {"generator", scriptKit.generator}}}};
    }
    const EmsdkInfo emsdk = Exporter::detectEmsdk(AppSettings::getEmsdkPath());
    data["web"] = {
        {"available", emsdk.found},
        {"emsdk", emsdk.found ? emsdk.description : std::string("not found (the user sets it in Edit > Preferences > External Tools; read-only over MCP)")},
        {"output_dir", FileUtils::pathToGenericUtf8(defaultOutputDir(project, ExportMode::Web))}
    };
    const auto& sourceSettings = project->getSourceCodeExportSettings();
    std::set<ShaderBackend> sourceBackends;
    if (sourceSettings.graphicBackendsConfigured && !sourceSettings.graphicBackends.empty()) sourceBackends = sourceSettings.graphicBackends;
    else sourceBackends = targetPlatformsBackends(project);
    data["source"] = {
        {"available", true},
        {"backends", backendList(sourceBackends)},
        {"platforms", {"windows", "macos", "linux", "android", "ios", "web"}},
        {"output_dir", FileUtils::pathToGenericUtf8(defaultOutputDir(project, ExportMode::SourceCode))}
    };
    data["all_backends"] = McpValues::shaderBackendTokensText();

    // S30: the prebuilt player runtimes of every platform, and what each platform's build lacks
    const std::vector<PlayerInfo> installed = PlayerRuntimes::list();
    Json players = Json::array();
    Json platforms = Json::object();
    for (BuildPlatform target : {BuildPlatform::Windows, BuildPlatform::Linux, BuildPlatform::MacOS, BuildPlatform::Android,
                                 BuildPlatform::IOS, BuildPlatform::Web}) {
        for (const std::string& backend : jasperengine::editor::platformBackends(target)) {
            for (bool development : {false, true}) {
                const std::string id = PlayerRuntimes::runtimeId(buildPlatformName(target), platformArch(target), backend, development);
                auto it = std::find_if(installed.begin(), installed.end(), [&id](const PlayerInfo& p) {
                    return p.id == id && p.engineVersion == PlayerRuntimes::editorVersion();
                });
                Json item = {{"id", id}, {"installed", it != installed.end()}};
                if (it != installed.end()) item["size_mb"] = std::round(double(it->sizeBytes) / (1024.0 * 1024.0) * 10.0) / 10.0;
                players.push_back(item);
            }
        }
        Json missingTools = Json::array();
        if (target == BuildPlatform::Android) {
            const platform::AndroidToolchain tools =
                platform::AndroidTools::discover(project->getAndroidProjectSettings().targetSdk);
            for (const std::string& tool : tools.missing) missingTools.push_back(tool);
        } else if (target == BuildPlatform::IOS) {
            const platform::XcodeChoice xcode = platform::findXcode();
            if (!xcode.found()) missingTools.push_back(xcode.missing + " (the build is the Xcode project)");
        }
        // what Build would do for its default graphics API (R5)
        ExportConfig config;
        config.mode = ExportMode::Player;
        config.platform = target;
        parseBuildMethod(project->getBuildMethod(), config.method);
        std::string findError;
        const std::string runtimeId = Exporter::playerIdFor(config, project->isDevelopmentBuild());
        const std::optional<PlayerInfo> runtime = PlayerRuntimes::find(runtimeId, {}, false, findError);
        const BuildMethodChoice choice = Exporter::chooseBuildMethod(project, config, runtime ? &*runtime : nullptr);
        // a development editor's missing runtime this computer cannot build (an Apple one off a Mac, a
        // Windows one off Windows): where it is built, and the source export that works here
        const std::string host = buildPlatformName(hostBuildPlatform());
        if (!runtime && !PlayerRuntimes::isReleaseEditor() && !PlayerRuntimes::hostBuildsRuntime(runtimeId, host))
            missingTools.push_back("the " + runtimeId + " player runtime: " + PlayerRuntimes::localRuntimeHint(runtimeId, host));
        // S103: an Android Compile build's route, and the managed tools it lacks
        if (target == BuildPlatform::Android && choice.method == BuildMethod::Compile) {
            toolchains::ProbeContext context;
            context.androidTargetSdk = project->getAndroidProjectSettings().targetSdk;
            missingTools = Json::array();
            for (const toolchains::Probe& probe :
                 toolchains::probeAll({choice.androidRoute == AndroidRoute::Template ? "android-template" : "android"}, context))
                if (!probe.ok()) missingTools.push_back(probe.displayName + ": " + probe.message + (probe.next.empty() ? "" : " (" + probe.next + ")"));
        }
        platforms[buildPlatformName(target)] = {{"target", project->isTargetPlatform(target)},
                                                {"method", buildMethodName(choice.method)},
                                                {"compile_reasons", choice.reasons},
                                                {"android_route", androidRouteName(choice.androidRoute)},
                                                {"carried", choice.method == BuildMethod::Prebuilt ? choice.carried : std::vector<std::string>{}},
                                                {"tools_missing", missingTools},
                                                {"output_dir", FileUtils::pathToGenericUtf8(defaultPlayerDir(project, target))}};
    }
    data["players"] = players;
    data["platforms"] = platforms;
    data["target_platforms"] = targetPlatformNames(project);
    data["default_platform"] = buildPlatformName(project->defaultBuildPlatform());
    data["build_method"] = project->getBuildMethod();
    data["editor_version"] = PlayerRuntimes::editorVersion();

    Json scenes = Json::array();
    const uint32_t startId = project->getStartSceneId();
    for (const SceneProject& scene : project->getScenes()) {
        if (scene.filepath.empty() || !scene.inBuild) continue;
        scenes.push_back({{"id", scene.id}, {"name", scene.name}, {"start", scene.id == startId}});
    }
    data["scenes"] = scenes;

    // the list as a build would ship it (S64); the time and the reads are what closed scenes add
    const auto listStart = std::chrono::steady_clock::now();
    const ShaderListStatus list = project->refreshClosedSceneShaderKeys(answerLimit(project));
    data["shader_list_ms"] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - listStart).count();
    data["shader_list_scenes_read"] = list.scenesRead;
    data["shaders_complete"] = list.complete();
    data["shaders_unreadable_scenes"] = unreadableScenesJson(list);
    if (!list.complete()) {
        const JobPtr job = shaderListJob(ctx, project);
        data["shaders_pending_scenes"] = list.pendingScenes;
        data["shaders_job_id"] = job->id();
    }

    const ShaderOverrides& overrides = project->getShaderOverrides();
    // what the scenes need and every build ships, before the manual picks
    std::set<ShaderKey> sceneKeys;
    project->collectBuildShaderKeys(sceneKeys);
    const std::set<ShaderKey> fromScenes = project->finishBuildShaderKeys(sceneKeys, {}, {});
    std::set<ShaderKey> all = fromScenes;
    for (ShaderKey key : overrides.additions) all.insert(ShaderPool::normalizeKey(key));
    for (ShaderKey key : overrides.exclusions) all.insert(ShaderPool::normalizeKey(key));
    size_t included = 0;
    Json shaders = Json::array();
    for (ShaderKey key : all) {
        const bool excluded = overrides.exclusions.count(key) > 0;
        if (!excluded) included++;
        if (args.value("include_shaders", false)) {
            Json item = {{"key", shaderKeyText(key)}, {"name", shaderName(key)}, {"from_scenes", fromScenes.count(key) > 0},
                         {"shader", ShaderPool::getShaderStr(ShaderPool::getShaderTypeFromKey(key), ShaderPool::getPropertiesFromKey(key),
                                                             ShaderPool::getCustomIdFromKey(key))}};
            if (excluded) item["excluded"] = true;
            shaders.push_back(item);
        }
    }
    data["shader_count"] = included;
    if (args.value("include_shaders", false)) data["shaders"] = shaders;

    // Build Profiles (R23): the project's, and this user's active one
    const std::string activeProfile = buildprofiles::activeName(project->getProjectPath());
    Json profiles = Json::array();
    for (const BuildProfileEntry& entry : buildprofiles::list(project->getProjectPath())) {
        Json item = {{"name", entry.name}, {"platform", entry.readable ? buildPlatformName(entry.profile.platform) : ""},
                     {"active", buildprofiles::find({entry}, activeProfile) != nullptr}, {"readable", entry.readable}};
        if (!entry.readable) item["error"] = entry.error;
        profiles.push_back(item);
    }
    data["profiles"] = profiles;
    data["active_profile"] = activeProfile.empty() ? Json(nullptr) : Json(activeProfile);

    // content bundles (R13, R44): what each holds, computed; bounded (counts, the largest files, the
    // first warnings), `bundle` pages one bundle's whole file list. A project without bundles gets none.
    const std::string bundleArg = args.contains("bundle") && args["bundle"].is_string() ? args["bundle"].get<std::string>() : std::string();
    std::string bundleText;
    std::string bundleNext;
    if (!bundles::list(project->getProjectPath()).empty() || !bundleArg.empty()) {
        bundles::touch();
        const std::vector<BundlePanelInfo> infos = bundlepanel::describe(*project, project->defaultBuildPlatform());
        Json list = Json::array();
        size_t errors = 0;
        size_t traceMissing = 0;
        for (const BundlePanelInfo& info : infos) {
            std::vector<const BundlePanelFile*> largest;
            for (const BundlePanelFile& file : info.files) largest.push_back(&file);
            const size_t shown = std::min<size_t>(largest.size(), 5);
            std::partial_sort(largest.begin(), largest.begin() + static_cast<std::ptrdiff_t>(shown), largest.end(),
                              [](const BundlePanelFile* a, const BundlePanelFile* b) { return a->bytes != b->bytes ? a->bytes > b->bytes : a->path < b->path; });
            Json top = Json::array();
            for (size_t i = 0; i < shown; i++) top.push_back({{"path", largest[i]->path}, {"bytes", largest[i]->bytes}, {"reason", largest[i]->reason}});
            Json warnings = Json::array();
            for (size_t i = 0; i < info.warnings.size() && i < 20; i++) {
                const BundleDiagnostic& warning = info.warnings[i];
                warnings.push_back({{"code", warning.code}, {"message", warning.message}, {"file", warning.file}, {"line", warning.line}});
            }
            Json errorList = Json::array();
            for (const BundleDiagnostic& error : info.errors) errorList.push_back({{"code", error.code}, {"message", error.message}});
            errors += info.errors.size();
            // R41: what its scenes opened in Play that it does not hold, with the glob Add To Extra Paths adds
            std::vector<std::string> tracedPaths;
            for (const PlayTraceEntry& entry : info.playTraceMissing) tracedPaths.push_back(entry.path);
            Json traced = Json::array();
            for (size_t i = 0; i < info.playTraceMissing.size() && i < 20; i++) {
                const PlayTraceEntry& entry = info.playTraceMissing[i];
                traced.push_back({{"path", entry.path}, {"scene", entry.scene}, {"extra_path", bundleplay::extraPathFor(entry.path, tracedPaths)}});
            }
            traceMissing += info.playTraceMissing.size();
            Json item = {{"name", info.name}, {"scenes", info.scenes}, {"extra_paths", info.extraPaths}, {"include_in_build", info.includeInBuild},
                         {"key", bundles::keyName(info.key)}, {"file_count", info.files.size()}, {"bytes_estimate", info.bytes},
                         {"also_in_bytes", info.alsoInBytes}, {"top_files", top}, {"warning_count", info.warnings.size()},
                         {"warnings", warnings}, {"errors", errorList}};
            if (info.name != BundleDefinition::BASE) item["simulate_not_installed"] = info.simulateNotInstalled;
            if (!info.playTraceMissing.empty()) {
                item["play_trace_missing"] = traced;
                item["play_trace_missing_count"] = info.playTraceMissing.size();
            }
            list.push_back(item);
            bundleText += (bundleText.empty() ? "" : "; ") + info.name + " " + std::to_string(info.files.size()) + " file(s) ~" +
                          BuildReport::formatBytes(info.bytes) + (info.includeInBuild ? " in build" : " download only") +
                          (info.errors.empty() ? std::string() : ", " + std::to_string(info.errors.size()) + " error(s): " + info.errors.front().message);
        }
        data["bundles"] = list;
        const BundleSigningInfo signing = bundlepanel::signing(*project);
        data["bundle_signing"] = {{"key", signing.hasKey}, {"fingerprint", signing.fingerprint}, {"secret_key_from", signing.secretKeyFrom}};
        // R27, R39, R64: every listed key, by id (never a key); making or rotating one is a person's action
        Json listedKeys = Json::array();
        for (const BundleKeyInfo& key : signing.keys)
            listedKeys.push_back({{"id", key.id}, {"created", key.created}, {"signs", key.signing}, {"secret_available", key.secretAvailable}});
        data["bundle_signing"]["keys"] = listedKeys;
        Json contentKeys = Json::array();
        for (const BundleContentKeyInfo& key : signing.contentKeys)
            contentKeys.push_back({{"id", key.id}, {"created", key.created}, {"current", key.current}, {"secret_available", key.secretAvailable}});
        data["bundle_signing"]["content_keys"] = contentKeys;
        bundleText = " Bundles (sizes are source estimates): " + bundleText + "." +
                     (signing.hasKey ? std::string() : " No signing key: bundles cannot be exported until the user creates one (Build Settings > Bundles).");
        if (errors) bundleNext = "each bundle error names its fix (edit_bundle edits bundles)";
        if (traceMissing) {
            bundleText += " Play opened " + std::to_string(traceMissing) + " file(s) a bundle does not hold (play_trace_missing).";
            bundleNext = (bundleNext.empty() ? std::string() : bundleNext + "; ") +
                         "a build of the bundle lacks each play_trace_missing file: edit_bundle set extra_paths adds its extra_path";
        }
        if (!bundleArg.empty()) {
            const BundlePanelInfo* chosen = nullptr;
            for (const BundlePanelInfo& info : infos)
                if (lowerText(info.name) == lowerText(bundleArg)) chosen = &info;
            if (!chosen) {
                std::string names;
                for (const BundlePanelInfo& info : infos) names += (names.empty() ? "" : ", ") + info.name;
                call->fail("No bundle '" + bundleArg + "': the project has " + names + ".");
                return;
            }
            const size_t total = chosen->files.size();
            const long long asked = args.contains("files_from") && args["files_from"].is_number_integer() ? args["files_from"].get<long long>() : 0;
            const size_t from = static_cast<size_t>(std::clamp<long long>(asked, 0, static_cast<long long>(total)));
            const size_t end = std::min(total, from + 100);
            Json files = Json::array();
            for (size_t i = from; i < end; i++) {
                const BundlePanelFile& file = chosen->files[i];
                files.push_back({{"path", file.path}, {"bytes", file.bytes}, {"reason", file.reason}, {"also_in", file.alsoIn}});
            }
            data["bundle_files"] = {{"bundle", chosen->name}, {"from", from}, {"total", total}, {"files", files}};
            if (end < total)
                bundleNext = (bundleNext.empty() ? std::string() : bundleNext + "; ") + "files_from: " + std::to_string(end) + " lists the next files of " + chosen->name;
        }
    }

    {
        std::lock_guard<std::mutex> lock(manager().mutex);
        data["running_job"] = manager().active ? Json(manager().active->job->id()) : Json(nullptr);
        data["last_build"] = manager().lastBuild;
        data["last_executable"] = manager().lastExecutable.empty() ? Json(nullptr) : Json(FileUtils::pathToGenericUtf8(manager().lastExecutable));
    }
    // Asked why a file ships or what grew, agents grepped the project and guessed: the export's Build Report says (build-size-tools R33)
    if (!BuildReportHistory::last(project->getProjectPath()).empty())
        data["next"] = "get_build_report (group shipping): sizes, what grew, why a file ships";

    std::string text = std::string("Host ") + hostPlatformName() + ". Desktop player: " +
                       (missing.empty() ? "available" : "missing tools") + "; Web: " + (emsdk.found ? "available" : "no emsdk") +
                       "; source export: available. " + std::to_string(scenes.size()) + " scene(s) in the build, " +
                       std::to_string(included) + " shader(s).";
    if (!list.complete()) {
        text += " The shader list is incomplete, " + std::to_string(list.pendingScenes.size()) + " closed scene(s) left: get_job " +
                data["shaders_job_id"].get<std::string>() + " until it ends, then get_build_info again.";
    }
    for (const UnreadableScene& scene : list.unreadableScenes) text += " Cannot read scene " + scene.path + ": " + scene.error + ".";
    text += bundleText;
    if (!bundleNext.empty()) data["next"] = data.contains("next") ? data["next"].get<std::string>() + "; " + bundleNext : bundleNext;
    // S103 R25: the drop-in native plugins' conflicts and missing values fail builds; each names its fix
    {
        const NativePluginMerge::Effective native = NativePluginMerge::compute(*project);
        const std::string errors = native.errorFor("all");
        if (!errors.empty()) {
            Json lines = Json::array();
            for (const NativePluginMerge::Conflict& conflict : native.conflicts) lines.push_back({{"platforms", conflict.platforms}, {"error", conflict.message}});
            for (const NativePluginMerge::MissingValue& value : native.missing) {
                lines.push_back({{"platforms", value.platforms}, {"error", value.message},
                                 {"next", "set_project_settings {\"values\": {\"native_plugins." + value.plugin + "." + value.value + "\": \"...\"}}"}});
            }
            data["native_plugin_errors"] = lines;
            text += " Native plugins: " + errors;
        }
    }
    // the Run Devices (R21): probing spawns processes, so only when asked, off the main thread
    if (args.value("devices", false)) {
        builddevice::replyWithDevices(call, project, text, data);
        return;
    }
    call->ok(text, data);
}

// ------------------------------------------------------------------ get_build_report

void getBuildReportTool(const CallPtr& call) {
    Json data;
    std::string text, error;
    std::vector<std::string> next;
    // Check Build Content in Play (scene-check-presets-build-content R22): the last Play session's
    // left-out loads, without an export report
    if (call->args().value("play_loads", false)) {
        const PlayContentCheck& check = PlayContentCheck::get();
        if (!check.ran()) {
            call->fail("No Play session checked build content: it runs only when the project strips assets "
                       "(player.asset_stripping referenced_only, player.exclude_from_build, or an active Build Profile's exclusions); "
                       "play the game first (play {action: \"start\"}), then stop it.");
            return;
        }
        const size_t count = check.count();
        data = {{"play_loads", check.rowsJson(PlayContentCheck::kMaxLoads)}, {"play_loads_count", count}};
        if (count > PlayContentCheck::kMaxLoads) data["play_loads_omitted"] = count - PlayContentCheck::kMaxLoads;
        std::string summary = count == 0 ? "The last Play loaded nothing builds leave out."
                                         : std::to_string(count) + " file(s) the last Play loaded are not in builds.";
        const std::string nextText = check.next(*call->ctx().project());
        if (!nextText.empty()) {
            data["next"] = nextText;
            summary += " " + nextText;
        }
        call->ok(summary, data);
        return;
    }
    if (!buildReportInfo(call->ctx().project(), call->args(), data, text, next, error)) {
        call->fail(error);
        return;
    }
    if (!next.empty()) data["next"] = joinReportWords(next, " ");
    call->ok(text, data);
}

// ------------------------------------------------------------------ edit_build_shaders

void editBuildShadersTool(const CallPtr& call) {
    Project* project = call->ctx().project();
    const Json& args = call->args();
    ShaderOverrides next = project->getShaderOverrides();
    std::string error;
    const bool editing = args.contains("add") || args.contains("exclude") || args.contains("remove") || args.contains("clear");
    if (editing && !editShaderOverrides(args, next, error)) {
        call->fail(error);
        return;
    }
    const ShaderOverrides& current = project->getShaderOverrides();
    const bool changed = editing && (next.additions != current.additions || next.exclusions != current.exclusions);
    if (changed && !commitShaderOverrides(project, next, error)) {
        call->fail(error);
        return;
    }
    Json data = shaderOverridesJson(project->getShaderOverrides());
    const std::string text = std::string(changed ? "Shader overrides set (one project undo step, project.yaml saved): "
                                         : editing ? "Shader overrides unchanged (no undo step): " : "Shader overrides: ") +
                             std::to_string(data["added"].size()) + " added, " + std::to_string(data["excluded"].size()) +
                             " excluded besides the scenes' own shaders.";
    call->ok(text, data);
}

// ------------------------------------------------------------------ run_build

// Lines of a log that mean the program crashed or can't work (tools/smoke-test.sh fatal_lines)
bool isFatalLine(const std::string& line) {
    // JASPERENGINE CRASH: the engine's crash handler (docs/crash-diagnostics.md); its HANG lines are warnings
    static const std::regex fatal(R"(JASPERENGINE CRASH:|\(PANIC\)|[Mm]issing (precompiled )?shader|[Aa]ssertion|Aborted|Segmentation fault|terminate called|core dumped|AddressSanitizer|stack smashing)");
    return std::regex_search(line, fatal);
}

// Error lines of the player's log: Log::error ("(ERROR): ..."), Lua errors (a failed init(), a
// script that did not load)
bool isErrorLine(const std::string& line) {
    static const std::regex error(R"(\((ERROR|PANIC)\)|\[ERROR\]|Lua Error|Lua \w+\(\) failed|Failed to (load|execute) Lua|Script crash)");
    if (line.find("Failed to initialize audio output") != std::string::npos) return false;
    return std::regex_search(line, error);
}

bool isWarningLine(const std::string& line) {
    return line.rfind("(WARN)", 0) == 0;
}

// run_build's input script → timed actions (the send_input vocabulary; frames are 1/60 s)
bool parsePlayerInput(const Json& events, const std::string& defaultSpace, double gap, std::vector<PlayerAction>& out,
                      double& end, std::string& error) {
    double t = 0.0;
    auto lower = [](std::string text) { return lowerText(std::move(text)); };
    auto seconds = [](const Json& e, const char* msKey, const char* framesKey, const char* secondsKey, double fallback) {
        if (e.contains(secondsKey) && e[secondsKey].is_number()) return std::max(0.0, e[secondsKey].get<double>());
        if (e.contains(msKey) && e[msKey].is_number()) return std::max(0.0, e[msKey].get<double>() / 1000.0);
        if (e.contains(framesKey) && e[framesKey].is_number()) return std::max(0.0, e[framesKey].get<double>() / 60.0);
        return fallback;
    };
    auto readPoint = [](const Json& e, const char* xKey, const char* yKey, const char* arrayKey, double& x, double& y) {
        if (e.contains(arrayKey) && e[arrayKey].is_array() && e[arrayKey].size() >= 2 && e[arrayKey][0].is_number() &&
            e[arrayKey][1].is_number()) {
            x = e[arrayKey][0].get<double>();
            y = e[arrayKey][1].get<double>();
            return true;
        }
        if (e.contains(xKey) && e.contains(yKey) && e[xKey].is_number() && e[yKey].is_number()) {
            x = e[xKey].get<double>();
            y = e[yKey].get<double>();
            return true;
        }
        return false;
    };
    auto add = [&](PlayerAction::Kind kind, double at) -> PlayerAction& {
        PlayerAction action;
        action.kind = kind;
        action.at = at;
        out.push_back(action);
        return out.back();
    };
    static const std::map<std::string, std::string> modKeys = {
        {"shift", "shift"}, {"ctrl", "ctrl"}, {"control", "ctrl"}, {"alt", "alt"}, {"super", "super"}, {"cmd", "super"}, {"meta", "super"}};

    for (size_t i = 0; i < events.size(); i++) {
        const Json& e = events[i];
        const std::string where = "input[" + std::to_string(i) + "]: ";
        if (!e.is_object()) {
            error = where + "each event must be an object with a type";
            return false;
        }
        const std::string type = lower(e.value("type", ""));
        const std::string space = lower(e.value("space", defaultSpace));
        if (space != "window" && space != "normalized") {
            error = where + "space must be window (player window pixels from the top-left) or normalized (0..1)";
            return false;
        }
        const double hold = seconds(e, "hold_ms", "hold_frames", "hold_seconds", 0.1);
        std::vector<unsigned long> mods;
        if (e.contains("mods") && e["mods"].is_array()) {
            for (const Json& m : e["mods"]) {
                auto it = modKeys.find(m.is_string() ? lower(m.get<std::string>()) : std::string());
                if (it == modKeys.end()) {
                    error = where + "mods are shift, ctrl, alt, super";
                    return false;
                }
                mods.push_back(playerKeysym(it->second));
            }
        }
        if (type == "wait") {
            const double w = seconds(e, "ms", "frames", "seconds", -1.0);
            if (w < 0.0) {
                error = where + "wait needs ms, frames (1/60 s) or seconds";
                return false;
            }
            t += w;
            continue;
        }
        if (type == "screenshot") {
            add(PlayerAction::Screenshot, t);
            t += gap;
            continue;
        }
        if (type == "release_all") {
            add(PlayerAction::ReleaseAll, t);
            t += gap;
            continue;
        }
        if (type == "key") {
            const Json key = e.contains("key") ? e["key"] : Json();
            const unsigned long sym = key.is_string() ? playerKeysym(lower(key.get<std::string>())) : 0;
            if (!sym) {
                error = where + "unknown key " + key.dump() + " (names like space, enter, escape, a-z, 0-9, left, right, "
                        "up, down, shift, ctrl, alt, tab, backspace, f1-f12, kp_0-kp_9)";
                return false;
            }
            const std::string action = lower(e.value("action", "press"));
            if (action != "press" && action != "tap" && action != "down" && action != "up") {
                error = where + "key action must be press, down or up";
                return false;
            }
            if (action != "up") {
                for (unsigned long m : mods) add(PlayerAction::KeyDown, t).keysym = m;
                add(PlayerAction::KeyDown, t).keysym = sym;
            }
            if (action == "press" || action == "tap") t += hold;
            if (action != "down") {
                add(PlayerAction::KeyUp, t).keysym = sym;
                for (unsigned long m : mods) add(PlayerAction::KeyUp, t).keysym = m;
            }
            t += gap;
            continue;
        }
        if (type == "text") {
            const std::string text = e.value("text", "");
            if (text.empty()) {
                error = where + "text event needs text";
                return false;
            }
            const unsigned long shiftSym = playerKeysym("shift");
            for (size_t k = 0; k < text.size();) {
                const unsigned char c = static_cast<unsigned char>(text[k]);
                uint32_t cp = c;
                size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
                if (len > 1) cp = c & (0xFF >> (len + 1));
                for (size_t j = 1; j < len && k + j < text.size(); j++) cp = (cp << 6) | (static_cast<unsigned char>(text[k + j]) & 0x3F);
                k += len;
                bool shift = false;
                const unsigned long sym = playerCharKeysym(cp, shift);
                if (!sym) {
                    error = where + "can't type character U+" + std::to_string(cp);
                    return false;
                }
                if (shift) add(PlayerAction::KeyDown, t).keysym = shiftSym;
                add(PlayerAction::KeyDown, t).keysym = sym;
                t += 0.03;
                add(PlayerAction::KeyUp, t).keysym = sym;
                if (shift) add(PlayerAction::KeyUp, t).keysym = shiftSym;
                t += 0.03;
            }
            t += gap;
            continue;
        }
        if (type == "mouse") {
            const std::string action = lower(e.value("action", "click"));
            const std::string buttonName = e.contains("button") && e["button"].is_string() ? lower(e["button"].get<std::string>()) : "left";
            const int button = buttonName == "left" ? 1 : buttonName == "middle" ? 2 : buttonName == "right" ? 3 : 0;
            if (!button) {
                error = where + "button must be left, right or middle";
                return false;
            }
            double x = 0, y = 0;
            const bool hasPoint = readPoint(e, "x", "y", "position", x, y);
            if (!hasPoint && action != "scroll" && action != "up" && action != "down") {
                error = where + "mouse " + action + " needs x and y (or position [x,y])";
                return false;
            }
            const bool normalized = space == "normalized";
            auto moveTo = [&](double px, double py, double at) {
                PlayerAction& m = add(PlayerAction::Move, at);
                m.x = px;
                m.y = py;
                m.normalized = normalized;
            };
            if (hasPoint) moveTo(x, y, t);
            if (action == "move") {
            } else if (action == "down") {
                add(PlayerAction::ButtonDown, t).button = button;
            } else if (action == "up") {
                add(PlayerAction::ButtonUp, t).button = button;
            } else if (action == "click" || action == "double_click") {
                const int clicks = action == "double_click" ? 2 : 1;
                for (int c = 0; c < clicks; c++) {
                    add(PlayerAction::ButtonDown, t).button = button;
                    t += clicks == 2 ? std::min(hold, 0.08) : hold;
                    add(PlayerAction::ButtonUp, t).button = button;
                    if (c + 1 < clicks) t += 0.08;
                }
            } else if (action == "drag") {
                double tx = 0, ty = 0;
                if (!readPoint(e, "to_x", "to_y", "to", tx, ty)) {
                    error = where + "mouse drag needs to: [x,y]";
                    return false;
                }
                const int steps = std::clamp(e.value("steps", 10), 1, 1000);
                add(PlayerAction::ButtonDown, t).button = button;
                for (int k = 1; k <= steps; k++) {
                    t += 1.0 / 60.0;
                    moveTo(x + (tx - x) * k / steps, y + (ty - y) * k / steps, t);
                }
                t += 1.0 / 60.0;
                add(PlayerAction::ButtonUp, t).button = button;
            } else if (action == "scroll") {
                const double dy = e.value("dy", e.value("amount", 1.0));
                const double dx = e.value("dx", 0.0);
                auto clicks = [&](double amount, int positive, int negative) {
                    for (int k = 0; k < static_cast<int>(std::round(std::abs(amount))); k++) {
                        const int b = amount > 0 ? positive : negative;
                        add(PlayerAction::ButtonDown, t).button = b;
                        add(PlayerAction::ButtonUp, t).button = b;
                        t += 0.02;
                    }
                };
                clicks(dy, 4, 5);
                clicks(dx, 7, 6);
            } else {
                error = where + "mouse action must be click, double_click, down, up, move, drag or scroll";
                return false;
            }
            t += gap;
            continue;
        }
        if (type == "touch" || type == "gamepad") {
            error = where + type + " input can't be sent to a built player (keys, text and mouse only)";
            return false;
        }
        error = where + "type must be key, text, mouse, wait, screenshot or release_all";
        return false;
    }
    end = t;
    return true;
}

#ifndef _WIN32

struct PlayerShot {
    double at = 0.0;                 // seconds since launch
    bool done = false;
    std::string label;               // "screenshots_at", "screenshot", "input"
    bool fromPlayer = false;         // the player's own frame (--screenshot-at), else its window's pixels
    ScreenCapture capture;
};

struct PlayerRun {
    pid_t pid = -1;
    int fd = -1;
    std::string output;              // everything read (capped, tail kept)
    bool exited = false;
    int status = 0;
    bool terminating = false;
    bool killedByUs = false;
    std::chrono::steady_clock::time_point started;
    std::chrono::steady_clock::time_point terminateAt;
    std::chrono::steady_clock::time_point exitedAt;
    double seconds = 5.0;
    bool secondsGiven = false;       // else the run lasts until the input is done (+1.5 s)
    double inputEnd = 0.0;           // length of the input script
    int maxWidth = 1280;
    std::vector<unsigned long> windowsBefore;
    unsigned long window = 0;        // the player's window once found (input)
    double windowFoundAt = -1.0;     // seconds since launch
    double lastWindowSearch = -1.0;
    std::vector<PlayerShot> shots;   // the timed screenshots first (sorted), then the input's
    size_t timedShots = 0;           // shots[0..timedShots): the player writes them (--screenshot-at)
    fs::path shotDir;                // where: at-<i>.png
    fs::path exe;
    fs::path logPath;
    fs::path playerShot;             // the player's own --screenshot (run_build quit_after/screenshot_frame)
    LogFile logFile;                 // opened beneath the project when the run starts
    // input script
    std::vector<PlayerAction> actions;
    size_t nextAction = 0;
    double inputDelay = 1.0;
    double inputStartedAt = -1.0;    // seconds since launch
    PlayerInputSender* sender = nullptr;
    std::string inputMethod;
    std::string inputError;
    // input_script: the folder its shot steps write into (--input-shots); empty without one
    fs::path inputShots;
    // bundles: the files put in its data://bundles/ (null when the call named none), and that folder
    Json bundles;
    fs::path bundlesFolder;
};

constexpr size_t MAX_PLAYER_OUTPUT = 4 * 1024 * 1024;

void readPlayerOutput(PlayerRun& run) {
    if (run.fd < 0) return;
    char buffer[16384];
    while (true) {
        const ssize_t n = ::read(run.fd, buffer, sizeof(buffer));
        if (n > 0) {
            run.output.append(buffer, static_cast<size_t>(n));
            if (run.output.size() > MAX_PLAYER_OUTPUT) {
                const size_t drop = run.output.size() - MAX_PLAYER_OUTPUT / 2;
                run.output.erase(0, drop);
            }
            continue;
        }
        if (n == 0) {   // EOF: every writer closed
            ::close(run.fd);
            run.fd = -1;
        }
        return;   // EAGAIN or error
    }
}

double secondsSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

void closeRunInput(PlayerRun& run) {
    if (run.sender) {
        closePlayerInput(run.sender, run.window);
        run.sender = nullptr;
    }
}

// Due input actions: one time slot per editor frame, so a press always spans a frame
void runPlayerInput(PlayerRun& run, double elapsed) {
    if (run.actions.empty() || run.nextAction >= run.actions.size() || !run.inputError.empty() || run.exited) return;
    if (run.inputStartedAt < 0.0) {
        if (elapsed < run.inputDelay) return;
        // raised on top of the editor when found: give it a moment to draw there
        if (run.window && elapsed < run.windowFoundAt + 0.5) return;
        if (!run.window) {
            if (elapsed > run.inputDelay + 10.0) run.inputError = "the player opened no window to send the input to";
            return;
        }
        std::string error;
        run.sender = openPlayerInput(run.inputMethod, error);
        if (!run.sender) {
            run.inputError = error;
            return;
        }
        run.inputStartedAt = elapsed;
    }
    const double t = elapsed - run.inputStartedAt;
    if (run.actions[run.nextAction].at > t) return;
    const double slot = run.actions[run.nextAction].at;
    while (run.nextAction < run.actions.size() && run.actions[run.nextAction].at <= slot) {
        const PlayerAction& action = run.actions[run.nextAction++];
        if (action.kind == PlayerAction::Screenshot) {
            PlayerShot shot;
            shot.at = elapsed;
            shot.done = true;
            shot.label = "input";
            shot.capture = captureWindow(run.window, run.maxWidth);
            run.shots.push_back(std::move(shot));
            continue;
        }
        const std::string error = sendPlayerAction(run.sender, run.window, action);
        if (!error.empty()) {
            run.inputError = "input action " + std::to_string(run.nextAction) + ": " + error;
            return;
        }
    }
}

// The player's own --screenshot (R20), scaled to max_width like a window capture
ScreenCapture loadPlayerShot(const fs::path& path, int maxWidth) {
    ScreenCapture capture;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        capture.note = "the player wrote no screenshot (it quit before the frame, or its capture failed: see the log)";
        return capture;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    int w = 0, h = 0, channels = 0;
    unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 3);
    if (!pixels) {
        capture.note = "the player's screenshot is not a PNG";
        return capture;
    }
    int finalW = w, finalH = h;
    std::vector<uint8_t> scaled;
    const unsigned char* data = pixels;
    if (w > maxWidth) {
        finalW = maxWidth;
        finalH = std::max(1, static_cast<int>(std::lround(double(h) * maxWidth / w)));
        scaled.resize(static_cast<size_t>(finalW) * finalH * 3);
        if (stbir_resize_uint8_srgb(pixels, w, h, 0, scaled.data(), finalW, finalH, 0, STBIR_RGB)) data = scaled.data();
        else {
            finalW = w;
            finalH = h;
        }
    }
    auto append = [](void* context, void* chunk, int size) {
        auto* out = static_cast<std::vector<uint8_t>*>(context);
        out->insert(out->end(), static_cast<uint8_t*>(chunk), static_cast<uint8_t*>(chunk) + size);
    };
    capture.ok = stbi_write_png_to_func(append, &capture.png, finalW, finalH, 3, data, finalW * 3) != 0;
    stbi_image_free(pixels);
    capture.width = finalW;
    capture.height = finalH;
    capture.note = "the player's frame (" + std::to_string(w) + "x" + std::to_string(h) + ", " + FileUtils::pathToGenericUtf8(path) + ")";
    return capture;
}

void finishPlayerRun(const CallPtr& call, const std::shared_ptr<PlayerRun>& run) {
    closeRunInput(*run);
    readPlayerOutput(*run);
    if (run->fd >= 0) {
        ::close(run->fd);
        run->fd = -1;
    }

    // split into lines
    std::vector<std::string> lines;
    {
        std::stringstream ss(run->output);
        std::string line;
        while (std::getline(ss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
        }
    }
    Json fatal = Json::array();
    Json errors = Json::array();
    size_t errorCount = 0, warningCount = 0;
    // "JASPERENGINE CRASH: <reason> report=<folder>": the player's crash report folder
    std::string crashReport;
    for (const std::string& line : lines) {
        if (isFatalLine(line) && fatal.size() < 30) fatal.push_back(line);
        if (crashReport.empty() && line.find("JASPERENGINE CRASH:") != std::string::npos) {
            const size_t at = line.rfind(" report=");
            if (at != std::string::npos) crashReport = line.substr(at + 8);
        }
        if (isErrorLine(line)) {
            errorCount++;
            if (errors.size() < 30) errors.push_back(line.size() > 2000 ? line.substr(0, 2000) + "..." : line);
        } else if (isWarningLine(line)) {
            warningCount++;
        }
    }

    if (run->logFile) {
        run->logFile.write(run->output);
        run->logFile.close();
    }

    const int maxLines = std::max(0, std::min(2000, call->args().value("log_lines", 80)));
    Json tail = Json::array();
    for (size_t i = lines.size() > static_cast<size_t>(maxLines) ? lines.size() - maxLines : 0; i < lines.size(); i++) {
        tail.push_back(lines[i].size() > 2000 ? lines[i].substr(0, 2000) + "..." : lines[i]);
    }

    const double ran = std::chrono::duration<double>((run->exited ? run->exitedAt : std::chrono::steady_clock::now()) - run->started).count();
    Json data = {
        {"executable", FileUtils::pathToGenericUtf8(run->exe)},
        {"pid", run->pid},
        {"ran_seconds", ran},
        {"log_lines", lines.size()},
        {"log", tail},
        {"errors", errors},
        {"error_count", errorCount},
        {"warning_count", warningCount},
        {"fatal_lines", fatal},
        {"log_file", FileUtils::pathToGenericUtf8(run->logPath)}
    };
    if (!run->bundles.is_null()) {
        data["bundles"] = run->bundles;
        data["bundles_folder"] = FileUtils::pathToGenericUtf8(run->bundlesFolder);
    }
    if (!crashReport.empty()) {
        // an older engine printed the folder relative to the player's working directory (its own)
        fs::path report(crashReport);
        if (report.is_relative()) report = (run->exe.parent_path() / report).lexically_normal();
        data["crash_report"] = report.generic_string();
    }
    bool crashed = !fatal.empty();
    std::string how;
    if (run->killedByUs) {
        data["stopped_by_run_build"] = true;
        data["exit_code"] = nullptr;
        how = "ran for " + std::to_string(static_cast<int>(ran + 0.5)) + " s and was stopped";
    } else if (WIFEXITED(run->status)) {
        data["exit_code"] = WEXITSTATUS(run->status);
        data["exited_early"] = true;
        how = "exited by itself after " + std::to_string(static_cast<int>(ran + 0.5)) + " s with code " + std::to_string(WEXITSTATUS(run->status));
        // 10, 11: the input script failed or diverged (its [input] lines say how), not a crash
        const int code = WEXITSTATUS(run->status);
        if (code != 0 && !(!run->inputShots.empty() && (code == player::EXIT_INPUT_FAILED || code == player::EXIT_INPUT_DIVERGED))) crashed = true;
    } else if (WIFSIGNALED(run->status)) {
        const int sig = WTERMSIG(run->status);
        data["signal"] = sig;
        data["exited_early"] = true;
        crashed = true;
        how = "died from signal " + std::to_string(sig) + (sig == SIGSEGV ? " (segmentation fault)" : sig == SIGABRT ? " (abort)" : "");
    }
    data["crashed"] = crashed;

    ToolResult result;
    std::string text = FileUtils::pathToUtf8(run->exe.filename()) + " " + how + ". " + std::to_string(lines.size()) + " log line(s)";
    if (errorCount) text += ", " + std::to_string(errorCount) + " ERROR(S): " + errors[0].get<std::string>();
    if (!fatal.empty()) text += ", fatal: " + fatal[0].get<std::string>();
    text += ".";

    if (!run->actions.empty()) {
        Json input = {
            {"actions_done", run->nextAction},
            {"actions_total", run->actions.size()},
            {"method", run->inputMethod.empty() ? Json(nullptr) : Json(run->inputMethod)}
        };
        if (run->inputStartedAt >= 0.0) input["started_at_seconds"] = std::round(run->inputStartedAt * 1000.0) / 1000.0;
        if (!run->inputError.empty()) input["error"] = run->inputError;
        int wx = 0, wy = 0, ww = 0, wh = 0;
        if (run->window && !run->exited && playerWindowRect(run->window, wx, wy, ww, wh)) {
            input["window"] = {{"width", ww}, {"height", wh}};
        }
        data["input"] = input;
        if (!run->inputError.empty()) text += " Input failed: " + run->inputError + ".";
        else if (run->nextAction < run->actions.size()) text += " Input: " + std::to_string(run->nextAction) + "/" +
                                                                std::to_string(run->actions.size()) + " action(s) sent before the run ended.";
        else text += " Input: all " + std::to_string(run->actions.size()) + " action(s) sent (" + run->inputMethod + ").";
    }

    // input_script: its [input] lines and the PNGs of its shot steps (the first 4 as images)
    if (!run->inputShots.empty()) {
        Json inputLines = Json::array();
        Json inputShots = Json::array();
        std::string ending;
        for (const std::string& line : lines) {
            const size_t at = line.find("[input] ");
            if (at == std::string::npos) continue;
            const std::string entry = line.substr(at);
            if (inputLines.size() < 60) inputLines.push_back(entry.size() > 2000 ? entry.substr(0, 2000) + "..." : entry);
            if (entry.rfind("[input] done", 0) == 0 || entry.rfind("[input] failed", 0) == 0) ending = entry;
            if (entry.rfind("[input] shot ", 0) != 0) continue;
            const Json shot = Json::parse(entry.substr(13), nullptr, false);
            if (!shot.is_object()) continue;
            Json item = {{"name", shot.value("name", "")}, {"path", shot.value("path", "")}, {"frame", shot.value("frame", 0)},
                         {"width", shot.value("width", 0)}, {"height", shot.value("height", 0)}};
            if (result.images.size() < 4) {
                const ScreenCapture capture = loadPlayerShot(FileUtils::pathFromUtf8(item["path"].get<std::string>()), run->maxWidth);
                if (capture.ok) {
                    item["image"] = static_cast<int>(result.images.size());
                    result.images.push_back({Base64::encode(capture.png.data(), capture.png.size()), "image/png"});
                }
            }
            inputShots.push_back(item);
        }
        data["input_script"] = {{"lines", inputLines}, {"shots", inputShots}, {"shots_folder", FileUtils::pathToGenericUtf8(run->inputShots)}};
        text += " Input script: " + (ending.empty() ? std::string("no [input] done line (it did not finish)") : ending) + "; " +
                std::to_string(inputShots.size()) + " shot(s).";
    }

    // the timed screenshots: the PNGs the player wrote (--screenshot-at). A player built before it
    // refuses the option: no image then, never one read off the display
    const bool predatesShots = run->timedShots > 0 && run->output.find("unknown option --screenshot-at") != std::string::npos;
    for (size_t i = 0; i < run->timedShots; i++) {
        PlayerShot& shot = run->shots[i];
        shot.done = true;
        shot.fromPlayer = true;
        const fs::path png = run->shotDir / ("at-" + std::to_string(i) + ".png");
        std::error_code ec;
        if (predatesShots) {
            shot.capture.note = "this player predates player screenshots (--screenshot-at): rebuild it with build_project "
                                "(mode desktop), then run_build again";
        } else if (!fs::is_regular_file(png, ec)) {
            shot.done = ran >= shot.at;
            char seconds[32];
            std::snprintf(seconds, sizeof(seconds), "%g", shot.at);
            shot.capture.note = std::string("the player wrote no frame for ") + seconds +
                                " s (see the log; a player built before --screenshot-at writes none: rebuild it with build_project)";
        } else {
            shot.capture = loadPlayerShot(png, run->maxWidth);
            // when it was drawn: "Screenshot: <png> (WxH, at <seconds> s for ..." in its log
            const std::string mention = "Screenshot: " + png.string() + " (";
            const size_t line = run->output.find(mention);
            const size_t at = line == std::string::npos ? std::string::npos : run->output.find(", at ", line + mention.size());
            if (at != std::string::npos) shot.at = std::strtod(run->output.c_str() + at + 5, nullptr);
        }
    }
    if (predatesShots) {
        crashed = false;   // its exit 2 refused the option, the game never started
        data["crashed"] = false;
        if (run->timedShots > 1) text += " No screenshots: " + run->shots[0].capture.note + ".";
    }

    if (!run->playerShot.empty()) {
        PlayerShot shot;
        shot.at = ran;
        shot.done = true;
        shot.label = "screenshot";
        shot.capture = loadPlayerShot(run->playerShot, run->maxWidth);
        run->shots.push_back(shot);
    }
    std::stable_sort(run->shots.begin(), run->shots.end(), [](const PlayerShot& a, const PlayerShot& b) { return a.at < b.at; });
    Json shots = Json::array();
    for (const PlayerShot& shot : run->shots) {
        Json item = {{"at_seconds", std::round(shot.at * 100.0) / 100.0}, {"from", shot.fromPlayer ? std::string("player") : shot.label}};
        if (shot.capture.ok) {
            item["image"] = static_cast<int>(result.images.size());
            item["width"] = shot.capture.width;
            item["height"] = shot.capture.height;
            item["note"] = shot.capture.note;
            result.images.push_back({Base64::encode(shot.capture.png.data(), shot.capture.png.size()), "image/png"});
        } else {
            item["error"] = !shot.done ? "not taken: the player exited first" : shot.capture.note;
        }
        shots.push_back(item);
    }
    if (shots.size() == 1 && run->shots[0].label == "screenshot") {
        // the single screenshot of the plain call
        const PlayerShot& shot = run->shots[0];
        if (shot.capture.ok) {
            data["screenshot"] = {{"width", shot.capture.width}, {"height", shot.capture.height}, {"note", shot.capture.note}};
            text += " Screenshot: " + shot.capture.note + ".";
        } else {
            data["screenshot"] = nullptr;
            data["screenshot_error"] = shots[0]["error"];
            text += " No screenshot: " + shots[0]["error"].get<std::string>() + ".";
        }
    } else if (!shots.empty()) {
        data["screenshots"] = shots;
        text += " " + std::to_string(result.images.size()) + " screenshot(s), in time order (structured screenshots[]).";
    }
    if (!tail.empty()) {
        text += "\nLast log lines:";
        const size_t shown = std::min<size_t>(tail.size(), 15);
        for (size_t i = tail.size() - shown; i < tail.size(); i++) text += "\n  " + tail[i].get<std::string>();
    }
    result.text = text;
    result.structured = data;
    result.isError = false;   // a crash or a script error is a finding about the game, not a tool failure
    call->reply(std::move(result));
}

// resolutions: the player launched once per size (--resolution), one after another; the runs'
// results side by side, the first 4 images of them all (input-recorder-and-input-scripts R24)
void runBuildResolutions(const CallPtr& call, std::vector<std::string> sizes) {
    auto results = std::make_shared<std::vector<ToolResult>>();
    auto step = std::make_shared<std::function<void(size_t)>>();
    *step = [call, sizes, results, step](size_t index) {
        Json nested = call->args();
        nested.erase("resolutions");
        Json extra = nested.value("args", Json::array());
        extra.push_back("--resolution");
        extra.push_back(sizes[index]);
        nested["args"] = extra;
        McpServer::get().runNested(call, "run_build", nested, [call, sizes, results, step, index](const ToolResult& ran) {
            results->push_back(ran);
            if (index + 1 < sizes.size()) {
                (*step)(index + 1);
                return;
            }
            ToolResult merged;
            Json runs = Json::array();
            std::string text;
            for (size_t i = 0; i < results->size(); i++) {
                const ToolResult& r = (*results)[i];
                Json data = r.structured.is_object() ? r.structured : Json::object();
                data["resolution"] = sizes[i];
                // the run's images, renumbered into the merged result's (the first 4 overall)
                Json images = Json::array();
                for (const ToolImage& image : r.images) {
                    if (merged.images.size() >= 4) break;
                    images.push_back(static_cast<int>(merged.images.size()));
                    merged.images.push_back(image);
                }
                data["images"] = images;
                runs.push_back(data);
                text += (text.empty() ? "" : "\n") + sizes[i] + ": " + r.text.substr(0, r.text.find('\n'));
                merged.isError = merged.isError || r.isError;
            }
            merged.text = text;
            merged.structured = {{"runs", runs}};
            call->reply(std::move(merged));
            // (the chain held itself)
            *step = nullptr;
        });
    };
    // the runs complete the call
    call->detach();
    (*step)(0);
}

// run_build bundles (content-bundles R44): copies the .jbundle files into the run's data://bundles/,
// in place of the ones an earlier run left there, so the run sees exactly these. Where that is, as
// the player resolves data:// (System::getUserDataPath): a prebuilt player's is its working
// directory, which run_build makes the build's folder (the project's Application Identifier names
// no folder for it: the runtime is the same for every game); a compiled game's is its per-user
// folder, named after the identifier of the settings it was built with (its Build Profile's).
bool runDataFolder(Project* project, const fs::path& exe, fs::path& dataDir, std::string& error) {
    std::string method, profileName;
    {
        std::ifstream in(exe.parent_path() / "content-manifest.json", std::ios::binary);
        const Json manifest = in ? Json::parse(in, nullptr, false) : Json();
        auto text = [&](const char* key) {
            return manifest.is_object() && manifest.contains(key) && manifest[key].is_string() ? manifest[key].get<std::string>() : std::string();
        };
        method = text("method");
        profileName = text("buildProfile");
    }
    if (method.empty()) {
        // a protected build keeps its content-manifest.json inside its encrypted pack (content-bundles
        // R50); the pack's clear part tells the methods apart: a prebuilt player's carries the key block
        // (R59), a compiled game's keys are in its binary. (A protected compiled game's Build Profile
        // is in its pack too: its data:// is resolved from the project's own settings)
        std::error_code ec;
        const fs::path pack = exe.parent_path() / "content.jpak";
        jasperengine::bundle::BundlePack reader;
        std::vector<uint8_t> block;
        if (fs::is_regular_file(pack, ec) && reader.openFile(pack) == jasperengine::bundle::PackStatus::Ok && reader.isEncrypted())
            method = reader.clearBlock(block) ? "prebuilt" : "compile";
    }
    if (method == "prebuilt") {
        dataDir = exe.parent_path();
        return true;
    }
    if (method != "compile") {
        error = "bundles: " + FileUtils::pathToGenericUtf8(exe.parent_path()) + " has no content-manifest.json naming its build method: build it "
                "again with build_project.";
        return false;
    }
    std::shared_ptr<Project> settings;
    std::vector<BuildWarning> warnings;
    if (profileName.empty()) {
        settings = resolveBuildSettings(*project, nullptr, warnings, error);
    } else {
        BuildProfile profile;
        if (buildprofiles::load(project->getProjectPath(), profileName, profile, error))
            settings = resolveBuildSettings(*project, &profile, warnings, error);
    }
    if (!settings) {
        error = "bundles: the settings this compiled game was built with do not resolve (" + error + "): build it again with build_project.";
        return false;
    }
    const std::string identifier = Exporter::desktopDataIdentifier(*settings, project->getName());
    const std::string folder = jasperengine::FileUtils::xdgDataFolder(identifier);
    if (folder.empty()) {
        error = "bundles: a compiled game keeps data:// in its per-user folder (" + identifier + "), which run_build finds on Linux "
                "only. Build it with method prebuilt, whose data:// is the build's folder.";
        return false;
    }
    dataDir = FileUtils::pathFromUtf8(folder);
    return true;
}

bool placeRunBundles(Project* project, const fs::path& exe, const Json& files, Json& placed, fs::path& folder, std::string& error) {
    if (!files.is_array()) {
        error = "bundles must be a list of .jbundle paths (absolute or project-relative).";
        return false;
    }
    fs::path dataDir;
    if (!runDataFolder(project, exe, dataDir, error)) return false;
    std::error_code ec;
    std::vector<fs::path> sources;
    for (const Json& item : files) {
        if (!item.is_string()) {
            error = "bundles must be a list of .jbundle paths (absolute or project-relative).";
            return false;
        }
        fs::path file = FileUtils::pathFromUtf8(item.get<std::string>());
        if (file.is_relative()) file = project->getProjectPath() / file;
        if (file.extension() != ".jbundle" || !fs::is_regular_file(file, ec)) {
            error = "bundles: " + FileUtils::pathToGenericUtf8(file) + " is not a .jbundle file (build_project bundle exports them).";
            return false;
        }
        sources.push_back(file);
    }
    // (a compiled game that never ran has no data folder yet: it makes it at start, as this does)
    fs::create_directories(dataDir, ec);
    folder = dataDir / "bundles";
    if (!safewrite::createDirectoriesResolvedBeneath(dataDir, folder, error)) {
        error = "bundles: " + error + ".";
        return false;
    }
    std::vector<fs::path> earlier;
    for (const auto& entry : fs::directory_iterator(folder, ec))
        if (entry.path().extension() == ".jbundle") earlier.push_back(entry.path());
    for (const fs::path& file : earlier) {
        if (!safewrite::removeFileResolvedBeneath(dataDir, file, error)) {
            error = "bundles: " + error + ".";
            return false;
        }
    }
    placed = Json::array();
    for (const fs::path& source : sources) {
        const fs::path target = folder / source.filename();
        if (!safewrite::copyResolvedBeneath(dataDir, source, target, true, error)) {
            error = "bundles: " + error + ".";
            return false;
        }
        placed.push_back(FileUtils::pathToGenericUtf8(target));
    }
    return true;
}

void runBuildTool(const CallPtr& call) {
    McpContext& ctx = call->ctx();
    Project* project = ctx.project();
    const Json& args = call->args();
    if (args.contains("resolutions") && args["resolutions"].is_array() && !args["resolutions"].empty()) {
        std::vector<std::string> sizes;
        for (const Json& item : args["resolutions"]) {
            int width = 0, height = 0;
            std::string error;
            if (!item.is_string() || !recordinput::parseResolution(item.get<std::string>(), width, height, error)) {
                call->fail("resolutions: " + (item.is_string() ? error : std::string("each is a \"WxH\" string")) + ".");
                return;
            }
            sizes.push_back(std::to_string(width) + "x" + std::to_string(height));
        }
        if (args.contains("device") || sizes.size() > 8) {
            call->fail(args.contains("device") ? "resolutions runs this computer's player: drop device." : "At most 8 resolutions.");
            return;
        }
        runBuildResolutions(call, std::move(sizes));
        return;
    }
    // R23: a device's run (Android, the iOS Simulator, the browser)
    if (args.contains("device") && args["device"].is_string()) {
        if (args.contains("bundles")) {
            call->fail("bundles places files beside this computer's player: drop device (a device's game downloads its bundles itself).");
            return;
        }
        builddevice::runBuildOnDevice(call);
        return;
    }

    fs::path exe;
    const std::string pathText = args.value("path", "");
    if (!pathText.empty()) {
        exe = FileUtils::pathFromUtf8(pathText);
        if (!exe.is_absolute()) {
            call->fail("path must be absolute: the player executable or the build's output directory.");
            return;
        }
    } else {
        std::lock_guard<std::mutex> lock(manager().mutex);
        exe = manager().lastExecutable;
        if (exe.empty()) exe = defaultOutputDir(project, ExportMode::Desktop);
    }
    std::error_code ec;
    if (fs::is_directory(exe, ec)) {
        const fs::path dir = exe;
        exe = dir / executableName(project);
        if (!fs::is_regular_file(exe, ec)) {
            // the only executable file in it
            std::vector<fs::path> found;
            for (const auto& entry : fs::directory_iterator(dir, ec)) {
                if (entry.is_regular_file(ec) && ::access(entry.path().c_str(), X_OK) == 0 &&
                    entry.path().extension() != ".so" && entry.path().extension() != ".sh") {
                    found.push_back(entry.path());
                }
            }
            if (found.size() != 1) {
                call->fail("No player executable in " + FileUtils::pathToGenericUtf8(dir) + " (expected " + executableName(project) +
                           "). Build one with build_project mode desktop, or pass path.");
                return;
            }
            exe = found.front();
        }
    }
    if (!fs::is_regular_file(exe, ec) || ::access(exe.c_str(), X_OK) != 0) {
        call->fail("No executable at " + FileUtils::pathToGenericUtf8(exe) + ". Build a Desktop player with build_project first, or pass path.");
        return;
    }
    // run_build runs ONLY the executable this project's build produced, UNCHANGED: the editor
    // recorded its identity (resolved path, device/inode, size, mtime, SHA-256) right after the build
    // in .jasperengine/user, which agents can't write; every field must still match and the path must
    // not be a symbolic link (util/BuiltPlayers.h). No other program runs.
    if (const std::string why = builtplayers::verify(project->getProjectInternalPath(), exe); !why.empty()) {
        std::string fix = " Build it with build_project (mode desktop), then run_build runs that player.";
        if (why.find("not built by this editor") != std::string::npos) {
            // e.g. a player exported from the GUI Export window: it was built, but not by build_project
            fix = " run_build only runs the player build_project made for this project (a player exported from the Export "
                  "window is not recorded): build it with build_project (mode desktop), or run it from the Export window "
                  "(Build And Run).";
        }
        call->fail("run_build runs the player this project built, unchanged. " + FileUtils::pathToGenericUtf8(exe) + ": " + why +
                   "." + fix);
        return;
    }

    auto run = std::make_shared<PlayerRun>();
    run->exe = exe;
    run->maxWidth = std::max(64, std::min(4096, args.value("max_width", 1280)));
    // content-bundles R44: the .jbundle files this run's data://bundles/ holds
    if (args.contains("bundles") && !args["bundles"].is_null()) {
        std::string error;
        if (!placeRunBundles(project, exe, args["bundles"], run->bundles, run->bundlesFolder, error)) {
            call->fail(error);
            return;
        }
    }

    // input script
    double inputEnd = 0.0;
    if (args.contains("input") && !args["input"].is_null()) {
        const std::string why = playerInputUnsupported();
        if (!why.empty()) {
            call->fail("input is not supported here: " + why + ". Run without input (log + screenshots only).");
            return;
        }
        if (!args["input"].is_array() || args["input"].empty() || args["input"].size() > 500) {
            call->fail("input must be an array of 1-500 events, e.g. [{\"type\":\"key\",\"key\":\"space\"}, "
                       "{\"type\":\"wait\",\"ms\":500}, {\"type\":\"screenshot\"}].");
            return;
        }
        std::string error;
        const std::string space = lowerText(args.value("space", "window"));
        const double gap = std::clamp(args.value("gap_ms", 50.0), 0.0, 10000.0) / 1000.0;
        if (!parsePlayerInput(args["input"], space, gap, run->actions, inputEnd, error)) {
            call->fail(error + ".");
            return;
        }
        std::stable_sort(run->actions.begin(), run->actions.end(), [](const PlayerAction& a, const PlayerAction& b) { return a.at < b.at; });
        run->inputDelay = std::clamp(args.value("input_delay_seconds", 1.0), 0.0, 120.0);
    }

    // input_script: the engine's own input interpreter in the player, on any desktop and headless
    // (input-recorder-and-input-scripts R24): its frame rate, the ready frame and its end are the player's
    std::vector<std::string> inputScriptArgs;
    if (args.contains("input_script") && args["input_script"].is_string()) {
        if (!run->actions.empty()) {
            call->fail("Pass input_script (the engine's input, any desktop) or input (X11 events), not both.");
            return;
        }
        const std::string scriptText = args["input_script"].get<std::string>();
        std::shared_ptr<input::ParsedScript> script;
        std::string error;
        if (!recordinput::RecordInput::get().loadReplay(scriptText, script, error)) {
            call->fail(error);
            return;
        }
        fs::path scriptPath = FileUtils::pathFromUtf8(scriptText);
        if (scriptPath.is_relative()) scriptPath = project->getProjectPath() / scriptPath;
        // its shots: Recordings/Input/<stem>/player/, a folder per --resolution
        run->inputShots = project->getProjectPath() / "Recordings" / "Input" / recordinput::fileStem(scriptPath) / "player";
        const Json& extra = args.value("args", Json::array());
        for (size_t i = 0; extra.is_array() && i + 1 < extra.size(); i++) {
            if (extra[i] == "--resolution" && extra[i + 1].is_string()) run->inputShots /= extra[i + 1].get<std::string>();
        }
        fs::create_directories(run->inputShots, ec);
        for (const auto& entry : fs::directory_iterator(run->inputShots, ec)) {
            if (entry.path().extension() == ".png") fs::remove(entry.path(), ec);
        }
        inputScriptArgs = {"--input-script", scriptPath.string(), "--input-shots", run->inputShots.string(), "--quit-after-input"};
    }

    // screenshots: screenshots_at (seconds since launch), else the single screenshot
    double lastShot = 0.0;
    if (args.contains("screenshots_at") && !args["screenshots_at"].is_null()) {
        if (!args["screenshots_at"].is_array() || args["screenshots_at"].size() > 20) {
            call->fail("screenshots_at must be a list of at most 20 times in seconds since launch, e.g. [2, 4.5].");
            return;
        }
        for (const Json& at : args["screenshots_at"]) {
            if (!at.is_number() || at.get<double>() < 0.0 || at.get<double>() > 300.0) {
                call->fail("screenshots_at entries are seconds since launch (0-300).");
                return;
            }
            PlayerShot shot;
            shot.at = std::max(0.1, at.get<double>());
            shot.label = "screenshots_at";
            run->shots.push_back(shot);
            lastShot = std::max(lastShot, shot.at);
        }
    }
    const bool hasInputShots = std::any_of(run->actions.begin(), run->actions.end(),
                                           [](const PlayerAction& a) { return a.kind == PlayerAction::Screenshot; });

    // how long: seconds, else long enough for the input and the screenshots
    double defaultSeconds = 5.0;
    if (!run->actions.empty()) defaultSeconds = std::max(defaultSeconds, run->inputDelay + inputEnd + 1.5);
    if (lastShot > 0.0) defaultSeconds = std::max(defaultSeconds, lastShot + 0.5);
    run->seconds = std::max(0.5, std::min(300.0, args.value("seconds", defaultSeconds)));
    run->secondsGiven = args.contains("seconds") && args["seconds"].is_number();
    run->inputEnd = inputEnd;

    // the player's own run control (R17): it counts the frames, quits and writes its frame itself,
    // so no window capture is needed (and it works headless)
    std::vector<std::string> controlArgs;
    if (args.contains("quit_after") && args["quit_after"].is_number_integer())
        controlArgs.insert(controlArgs.end(), {"--quit-after", std::to_string(args["quit_after"].get<long long>())});
    if (args.contains("fixed_fps") && args["fixed_fps"].is_number())
        controlArgs.insert(controlArgs.end(), {"--fixed-fps", std::to_string(args["fixed_fps"].get<double>())});
    if (args.value("after_ready", false)) controlArgs.push_back("--after-ready");
    if (args.value("headless", false)) controlArgs.push_back("--headless");
    controlArgs.insert(controlArgs.end(), inputScriptArgs.begin(), inputScriptArgs.end());
    const bool playerControl = !controlArgs.empty() || args.contains("screenshot_frame");
    if (playerControl) {
        if (args.contains("screenshot_frame") && args["screenshot_frame"].is_number_integer())
            controlArgs.insert(controlArgs.end(), {"--screenshot-frame", std::to_string(args["screenshot_frame"].get<long long>())});
        if (!run->actions.empty() && args.value("headless", false)) {
            call->fail("input needs the player's window: run without headless.");
            return;
        }
        // the player ends the run itself: seconds is only the limit
        if (!run->secondsGiven) run->seconds = 300.0;
    }
    const bool wantScreenshot = args.value("screenshot", run->shots.empty() && !hasInputShots && run->inputShots.empty());
    if (playerControl && wantScreenshot && run->shots.empty()) {
        const fs::path logs = project->getProjectInternalPath() / "logs";
        fs::create_directories(logs, ec);
        static std::atomic<unsigned> shotCounter{0};
        run->playerShot = logs / ("run-shot-" + std::to_string(++shotCounter) + ".png");
        fs::remove(run->playerShot, ec);
        controlArgs.insert(controlArgs.end(), {"--screenshot", run->playerShot.string()});
    } else if (wantScreenshot && run->shots.empty()) {
        PlayerShot shot;
        const double after = args.value("screenshot_after_seconds", std::min(3.0, run->seconds * 0.8));
        shot.at = std::max(0.1, std::min(after, run->seconds));
        shot.label = "screenshot";
        run->shots.push_back(shot);
    }
    // the timed screenshots are the player's own frames, headless or not (#989): a grab of the
    // display read whatever was there (the editor itself, under a headless player)
    if (!run->shots.empty()) {
        std::stable_sort(run->shots.begin(), run->shots.end(), [](const PlayerShot& a, const PlayerShot& b) { return a.at < b.at; });
        run->timedShots = run->shots.size();
        static std::atomic<unsigned> shotDirCounter{0};
        run->shotDir = project->getProjectInternalPath() / "logs" / ("run-shots-" + std::to_string(++shotDirCounter));
        fs::remove_all(run->shotDir, ec);
        fs::create_directories(run->shotDir, ec);
        std::string times;
        for (const PlayerShot& shot : run->shots) times += (times.empty() ? "" : ",") + std::to_string(shot.at);
        controlArgs.insert(controlArgs.end(), {"--screenshot-at", times, "--screenshot-dir", run->shotDir.string()});
    }
    if (!run->actions.empty()) run->windowsBefore = listTopLevelWindows();
    {
        const fs::path logs = project->getProjectInternalPath() / "logs";
        static std::atomic<unsigned> counter{0};
        run->logPath = logs / ("run-" + std::to_string(++counter) + ".log");
        // opened now, beneath the project (no link on the way followed), and kept for the output
        if (!run->logFile.open(project->getProjectPath(), run->logPath)) run->logPath.clear();
    }

    // stdbuf: a player's stdout into a pipe is block-buffered, and lost when it is killed
    std::vector<std::string> argStrings;
    for (const char* stdbuf : {"/usr/bin/stdbuf", "/bin/stdbuf"}) {
        if (::access(stdbuf, X_OK) == 0) {
            argStrings = {stdbuf, "-oL", "-eL"};
            break;
        }
    }
    argStrings.push_back(exe.string());
    argStrings.insert(argStrings.end(), controlArgs.begin(), controlArgs.end());
    if (args.contains("args") && args["args"].is_array()) {
        for (const Json& a : args["args"]) {
            if (!a.is_string()) {
                call->fail("args must be strings.");
                return;
            }
            argStrings.push_back(a.get<std::string>());
        }
    }
    std::vector<char*> argv;
    for (std::string& s : argStrings) argv.push_back(s.data());
    argv.push_back(nullptr);
    const std::string workDir = exe.parent_path().string();

    int pipeFds[2];
    if (!CommandRunner::makeCloexecPipe(pipeFds)) {
        call->fail("Could not create a pipe for the player's output.");
        return;
    }
    long maxFd = ::sysconf(_SC_OPEN_MAX);
    if (maxFd < 0 || maxFd > 65536) maxFd = 65536;

    pid_t pid = -1;
    {
        std::lock_guard<std::mutex> spawning(CommandRunner::spawnMutex());   // see makeCloexecPipe
        pid = ::fork();
    }
    if (pid < 0) {
        ::close(pipeFds[0]);
        ::close(pipeFds[1]);
        call->fail("Could not start the player (fork failed).");
        return;
    }
    if (pid == 0) {
        // child: async-signal-safe calls only
        ::setpgid(0, 0);
        const int devNull = ::open("/dev/null", O_RDONLY);
        if (devNull >= 0) ::dup2(devNull, 0);
        ::dup2(pipeFds[1], 1);
        ::dup2(pipeFds[1], 2);
        for (long fd = 3; fd < maxFd; fd++) ::close(static_cast<int>(fd));
        if (::chdir(workDir.c_str()) != 0) ::_exit(126);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::setpgid(pid, pid);
    ::close(pipeFds[1]);
    ::fcntl(pipeFds[0], F_SETFL, ::fcntl(pipeFds[0], F_GETFL) | O_NONBLOCK);
    ::fcntl(pipeFds[0], F_SETFD, FD_CLOEXEC);
    run->pid = pid;
    run->fd = pipeFds[0];
    run->started = std::chrono::steady_clock::now();
    Out::info("MCP run_build: started %s (pid %d)", FileUtils::pathToUtf8(exe).c_str(), static_cast<int>(pid));

    // without seconds, a player slow to open its window gets up to 10 s more (runPlayerInput)
    const double slack = run->secondsGiven || run->actions.empty() ? 0.0 : 10.0 + run->inputDelay;
    const int timeoutMs = static_cast<int>((run->seconds + slack + 15.0) * 1000.0);
    call->waitUntil([run]() {
        readPlayerOutput(*run);
        if (!run->exited) {
            int status = 0;
            const pid_t done = ::waitpid(run->pid, &status, WNOHANG);
            if (done == run->pid) {
                run->exited = true;
                run->status = status;
                run->exitedAt = std::chrono::steady_clock::now();
                closeRunInput(*run);
            }
        }
        const double elapsed = secondsSince(run->started);
        if (!run->exited && !run->terminating) {
            // the input's window (raised as soon as it opens): the timed screenshots need none
            if (!run->window && !run->actions.empty() && elapsed - run->lastWindowSearch >= 0.2) {
                run->lastWindowSearch = elapsed;
                run->window = findPlayerWindow(run->pid, &run->windowsBefore);
                if (run->window) run->windowFoundAt = elapsed;
            }
            runPlayerInput(*run, elapsed);
        }
        if (run->exited) {
            // the rest of the output: wait for EOF briefly (a child of the player may hold the pipe)
            return run->fd < 0 || secondsSince(run->exitedAt) > 1.0;
        }
        double limit = run->seconds;
        if (!run->secondsGiven && !run->actions.empty() && run->inputError.empty()) {
            // the input started late (the window opened late): it still runs to its end
            limit = run->inputStartedAt >= 0.0 ? std::max(limit, run->inputStartedAt + run->inputEnd + 1.5)
                                               : std::max(limit, elapsed + 0.5);
        }
        if (!run->terminating && elapsed >= limit) {
            run->terminating = true;
            run->killedByUs = true;
            run->terminateAt = std::chrono::steady_clock::now();
            closeRunInput(*run);
            ::kill(-run->pid, SIGTERM);
            ::kill(run->pid, SIGTERM);
        } else if (run->terminating && secondsSince(run->terminateAt) > 3.0) {
            ::kill(-run->pid, SIGKILL);
            ::kill(run->pid, SIGKILL);
        }
        return false;
    }, timeoutMs, [call, run](bool timedOut) {
        if (!run->exited) {
            ::kill(-run->pid, SIGKILL);
            ::kill(run->pid, SIGKILL);
            int status = 0;
            ::waitpid(run->pid, &status, 0);
            run->exited = true;
            run->status = status;
            run->exitedAt = std::chrono::steady_clock::now();
            run->killedByUs = true;
        }
        (void)timedOut;
        finishPlayerRun(call, run);
    });
}

#else

void runBuildTool(const CallPtr& call) {
    if (call->args().contains("device") && call->args()["device"].is_string()) {
        builddevice::runBuildOnDevice(call);
        return;
    }
    call->fail("run_build is not implemented on Windows yet: start the player from its output directory.");
}

#endif

} // namespace

void registerBuildTools(McpRegistry& registry) {
    using namespace schema;

    // Build And Run's Screenshot of this computer's player: run_build's window capture, on the main
    // thread (Xlib's), asked for from the run's worker; the windows as it starts, likewise
    platform::DeviceRuns::HostCapture host;
    host.windows = []() {
        auto promise = std::make_shared<std::promise<std::vector<unsigned long>>>();
        std::future<std::vector<unsigned long>> listed = promise->get_future();
        getEditorHost().enqueueMainThreadTask([promise]() { promise->set_value(listTopLevelWindows()); });
        // not listed in time: none (pid only), never an empty list, which would take any window
        if (listed.wait_for(std::chrono::seconds(10)) != std::future_status::ready) return std::optional<std::vector<unsigned long>>();
        return std::optional<std::vector<unsigned long>>(listed.get());
    };
    host.capture = [](long pid, const std::vector<unsigned long>* before, std::vector<uint8_t>& png, std::string& error) {
        auto promise = std::make_shared<std::promise<ScreenCapture>>();
        std::future<ScreenCapture> captured = promise->get_future();
        std::optional<std::vector<unsigned long>> windows;
        if (before) windows = *before;
        getEditorHost().enqueueMainThreadTask([pid, windows, promise]() {
            const unsigned long window = findPlayerWindow(pid, windows ? &*windows : nullptr);
            ScreenCapture capture;
            if (window) capture = captureWindow(window, 4096);
            else capture.note = "no window of the player (headless, or not X11)";
            promise->set_value(std::move(capture));
        });
        if (captured.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
            error = "the editor did not capture the player's window in time";
            return false;
        }
        ScreenCapture capture = captured.get();
        if (!capture.ok) {
            error = capture.note;
            return false;
        }
        png = std::move(capture.png);
        return true;
    };
    platform::DeviceRuns::setHostCapture(std::move(host));

    {
        ToolDef tool;
        tool.name = "get_build_info";
        tool.title = "Get Build Info";
        tool.description =
            "Build Settings before build_project: toolchains, scenes in build, shader count (include_shaders: keys "
            "for edit_build_shaders), bundles, last result (sizes: get_build_report).";
        tool.inputSchema = object({
            {"include_shaders", withDefault(boolean(""), false)},
            {"devices", withDefault(boolean(""), false)},
            {"bundle", string("")},
            {"files_from", integer("")}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getBuildInfoTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "get_build_report";
        tool.title = "Get Build Report";
        tool.group = "shipping";
        tool.description =
            "An export's Build Report (default: the last): sizes by category, largest, unreferenced and left-out files, size "
            "budgets. compare_to: what changed since another report; referenced_by: why each file ships.";
        tool.inputSchema = object({
            {"report", string("last (default), a history id or a build-report.json path.")},
            {"compare_to", string("previous, a history id or a path.")},
            {"referenced_by", array(Json{{"type", "string"}}, "Build or asset paths, at most 50.")},
            {"play_loads", boolean("The last Play's loads of files builds leave out (no export needed).")}
        });
        tool.annotations.readOnly = true;
        tool.annotations.idempotent = true;
        tool.handler = getBuildReportTool;
        registry.addTool(std::move(tool));
    }

    const Json jobTimeout = withDefault(number("", 0, 3600), 120);
    const Json stringItem = Json{{"type", "string"}};

    {
        ToolDef tool;
        tool.name = "build_project";
        tool.activity = ToolActivity::Build;  // busy policy (McpServer::busyRefusal)
        tool.title = "Build Project";
        tool.description =
            "Build Settings > Build, as a job. player: a game per platform; desktop/web: this "
            "computer/web; source: a CMake project; omitted: get_build_info's default platform. profile: a Build Profile sets "
            "platform, API, flavour, folder. bundle: a name or all: .jbundle files. run_device: Build And Run.";
        tool.inputSchema = object({
            {"mode", stringEnum("", {"player", "desktop", "web", "source"})},
            {"output_dir", string("Absolute, outside project.")},
            {"overwrite", withDefault(boolean("source: into a non-empty dir."), false)},
            {"start_scene", sceneRef("Also set as start scene.")},
            {"allow_missing_assets", withDefault(boolean(""), false)},
            {"graphics_api", string("opengl/vulkan/d3d11/metal-macos/opengles.")},
            {"platform", stringEnum("player/source.", {"windows", "macos", "linux", "android", "ios", "web"})},
            {"profile", string("")},
            {"bundle", string("")},
            {"method", withDefault(stringEnum("", {"auto", "prebuilt", "compile"}), "auto")},
            {"development", withDefault(boolean(""), false)},
            {"android_format", stringEnum("Default: project.", {"aab", "apk-per-abi", "apk"})},
            {"ios_simulator", withDefault(boolean("Unsigned simulator .app."), false)},
            {"run_device", string("")},
            {"patch", boolean("")},
            {"backends", array(stringItem, "source: opengl/opengles/d3d11/metal-macos/metal-ios/vulkan/all.")},
            {"build_type", withDefault(stringEnum("", {"Release", "Debug", "RelWithDebInfo", "MinSizeRel"}), "Release")},
            {"build_jobs", integer("")},
            {"shaders", object({
                {"add", array(stringItem, "Keys.")},
                {"exclude", array(stringItem, "")},
                {"reset", boolean("Clear add/exclude.")}
            })},
            {"wait", withDefault(boolean(""), true)},
            {"timeout_seconds", jobTimeout}
        });
        tool.annotations.openWorld = true;
        tool.allowedWhilePlaying = false;
        tool.handler = buildProjectTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "edit_build_shaders";
        tool.title = "Edit Build Shaders";
        tool.description =
            "Build Settings > Shaders without building: add or exclude shader keys besides the ones the scenes need "
            "(keys from get_build_info include_shaders), remove a key's override, clear all. One project undo step; "
            "no arguments lists them. build_project uses them.";
        tool.inputSchema = object({
            {"add", array(stringItem, "")},
            {"exclude", array(stringItem, "")},
            {"remove", array(stringItem, "")},
            {"clear", boolean("")}
        });
        tool.group = "shipping";
        tool.allowedWhilePlaying = false;
        tool.handler = editBuildShadersTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "generate_shaders";
        tool.activity = ToolActivity::Build;  // busy policy (McpServer::busyRefusal)
        tool.title = "Generate Shaders";
        tool.description =
            "Compile shader variants into output_dir as a job, without a player (build_project does this itself). "
            "Default: the shaders the project's scenes need. format header = C++ headers, binary = .sdat.";
        tool.inputSchema = object({
            {"output_dir", string("Absolute.")},
            {"backends", array(stringItem, "Graphics APIs. Default: all.")},
            {"format", withDefault(stringEnum("", {"header", "binary", "json"}), "header")},
            {"shaders", array(stringItem, "Shader keys.")},
            {"wait", withDefault(boolean(""), true)},
            {"timeout_seconds", jobTimeout}
        }, {"output_dir"});
        tool.annotations.openWorld = true;
        tool.handler = generateShadersTool;
        registry.addTool(std::move(tool));
    }

    {
        ToolDef tool;
        tool.name = "run_build";
        tool.title = "Run Build";
        tool.description =
            "Run the last build `seconds` here or on a device (get_build_info devices), screenshot it, stop it. input: "
            "send_input events (Linux/X11); input_script: a .input.json, any desktop, headless. bundles: into "
            "data://bundles/.";
        tool.inputSchema = object({
            {"path", string("")},
            {"device", string("")},
            {"keep_running", withDefault(boolean(""), false)},
            {"seconds", number("", 0.5, 300)},
            {"input", Json{{"type", "array"}, {"maxItems", 500}, {"items", anyObject("")}}},
            {"input_delay_seconds", withDefault(number("", 0, 120), 1)},
            {"input_script", string("")},
            {"resolutions", array(stringItem, "")},
            {"space", withDefault(stringEnum("", {"window", "normalized"}), "window")},
            {"gap_ms", withDefault(number("", 0, 10000), 50)},
            {"screenshots_at", array(number(""), "")},
            {"screenshot", boolean("")},
            {"screenshot_after_seconds", number("")},
            {"max_width", withDefault(integer("", 64, 4096), 1280)},
            {"args", array(stringItem, "")},
            {"headless", boolean("")},
            {"quit_after", integer("Frames.", 1, 1000000)},
            {"fixed_fps", number("", 1, 1000)},
            {"after_ready", boolean("")},
            {"screenshot_frame", integer("", 1, 1000000)},
            {"log_lines", withDefault(integer("", 0, 2000), 80)},
            {"bundles", array(stringItem, "")}
        });
        tool.annotations.openWorld = true;
        tool.handler = runBuildTool;
        registry.addTool(std::move(tool));
    }
}

}

// ------------------------------------------------------------------ X11 (last: Xlib's macros clash with engine names)

#if defined(__linux__) && defined(JASPERENGINE_HAS_X11_CLIPBOARD)

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <dlfcn.h>

namespace jasperengine::editor::mcp {
namespace {

int xErrors = 0;
int recordXError(Display*, XErrorEvent*) {
    xErrors++;
    return 0;
}

// Runs fn with an X error handler that records instead of exiting; main thread only
template <typename Fn>
void withXErrorsTrapped(Display* display, Fn fn) {
    XSync(display, False);
    xErrors = 0;
    auto previous = XSetErrorHandler(recordXError);
    fn();
    XSync(display, False);
    XSetErrorHandler(previous);
}

std::vector<unsigned long> listTopLevelWindows() {
    std::vector<unsigned long> out;
    Display* display = XOpenDisplay(nullptr);
    if (!display) return out;
    withXErrorsTrapped(display, [&]() {
        Window root = DefaultRootWindow(display);
        Window rootReturn, parentReturn;
        Window* children = nullptr;
        unsigned int count = 0;
        if (XQueryTree(display, root, &rootReturn, &parentReturn, &children, &count)) {
            for (unsigned int i = 0; i < count; i++) out.push_back(children[i]);
            if (children) XFree(children);
        }
    });
    XCloseDisplay(display);
    return out;
}

int maskShift(unsigned long mask) {
    int shift = 0;
    while (mask && !(mask & 1)) {
        mask >>= 1;
        shift++;
    }
    return shift;
}

int maskBits(unsigned long mask) {
    int bits = 0;
    mask >>= maskShift(mask);
    while (mask & 1) {
        mask >>= 1;
        bits++;
    }
    return bits;
}

ScreenCapture captureWindow(unsigned long window, int maxWidth) {
    ScreenCapture capture;
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        capture.note = "no X display (DISPLAY unset)";
        return capture;
    }
    withXErrorsTrapped(display, [&]() {
        Window root = DefaultRootWindow(display);
        XWindowAttributes rootAttr;
        if (!XGetWindowAttributes(display, root, &rootAttr)) {
            capture.note = "could not read the screen";
            return;
        }
        XWindowAttributes attr;
        if (!window || !XGetWindowAttributes(display, window, &attr) || attr.map_state != IsViewable) {
            capture.note = "the player's window is not shown";
            return;
        }
        Window child;
        int x = 0, y = 0;
        XTranslateCoordinates(display, window, root, 0, 0, &x, &y, &child);
        int w = attr.width, h = attr.height;
        // clip to the screen (XGetImage of the root fails outside it)
        const int x0 = std::max(0, x), y0 = std::max(0, y);
        const int x1 = std::min(rootAttr.width, x + w), y1 = std::min(rootAttr.height, y + h);
        if (x1 <= x0 || y1 <= y0) {
            capture.note = "the player window is off screen";
            return;
        }
        w = x1 - x0;
        h = y1 - y0;
        XImage* image = XGetImage(display, root, x0, y0, static_cast<unsigned>(w), static_cast<unsigned>(h), AllPlanes, ZPixmap);
        if (!image) {
            capture.note = "XGetImage failed";
            return;
        }
        std::vector<unsigned char> rgb(static_cast<size_t>(w) * h * 3);
        const int rs = maskShift(image->red_mask), gs = maskShift(image->green_mask), bs = maskShift(image->blue_mask);
        const int rb = maskBits(image->red_mask), gb = maskBits(image->green_mask), bb = maskBits(image->blue_mask);
        auto scale = [](unsigned long v, int bits) -> unsigned char {
            if (bits <= 0) return 0;
            if (bits >= 8) return static_cast<unsigned char>(v >> (bits - 8));
            return static_cast<unsigned char>((v * 255) / ((1u << bits) - 1));
        };
        for (int row = 0; row < h; row++) {
            for (int col = 0; col < w; col++) {
                const unsigned long pixel = XGetPixel(image, col, row);
                unsigned char* out = &rgb[(static_cast<size_t>(row) * w + col) * 3];
                out[0] = scale((pixel & image->red_mask) >> rs, rb);
                out[1] = scale((pixel & image->green_mask) >> gs, gb);
                out[2] = scale((pixel & image->blue_mask) >> bs, bb);
            }
        }
        XDestroyImage(image);

        int finalW = w, finalH = h;
        std::vector<unsigned char> scaled;
        const unsigned char* pixels = rgb.data();
        if (maxWidth > 0 && w > maxWidth) {
            finalW = maxWidth;
            finalH = std::max(1, static_cast<int>(static_cast<long long>(h) * maxWidth / w));
            scaled.resize(static_cast<size_t>(finalW) * finalH * 3);
            if (stbir_resize_uint8_srgb(rgb.data(), w, h, 0, scaled.data(), finalW, finalH, 0, STBIR_RGB)) {
                pixels = scaled.data();
            } else {
                finalW = w;
                finalH = h;
            }
        }
        auto append = [](void* context, void* data, int size) {
            auto* vec = static_cast<std::vector<uint8_t>*>(context);
            const auto* bytes = static_cast<const uint8_t*>(data);
            vec->insert(vec->end(), bytes, bytes + size);
        };
        if (!stbi_write_png_to_func(append, &capture.png, finalW, finalH, 3, pixels, finalW * 3)) {
            capture.note = "PNG encoding failed";
            capture.png.clear();
            return;
        }
        capture.ok = true;
        capture.width = finalW;
        capture.height = finalH;
        capture.note = "the player window (" + std::to_string(w) + "x" + std::to_string(h) + " at " + std::to_string(x0) + "," +
                       std::to_string(y0) + ")";
    });
    if (xErrors && !capture.ok && capture.note.empty()) capture.note = "X error while capturing";
    XCloseDisplay(display);
    return capture;
}

// The _NET_WM_PID of a window, -1 if it has none
long windowPid(Display* display, Window window) {
    static Atom pidAtom = 0;
    if (!pidAtom) pidAtom = XInternAtom(display, "_NET_WM_PID", True);
    if (!pidAtom) return -1;
    Atom type;
    int format = 0;
    unsigned long count = 0, after = 0;
    unsigned char* data = nullptr;
    long pid = -1;
    if (XGetWindowProperty(display, window, pidAtom, 0, 1, False, XA_CARDINAL, &type, &format, &count, &after, &data) == Success) {
        if (data && count == 1 && format == 32) pid = static_cast<long>(*reinterpret_cast<unsigned long*>(data));
        if (data) XFree(data);
    }
    return pid;
}

// Depth-first: the first viewable window of pid under parent (a window manager reparents)
Window findPidWindow(Display* display, Window parent, long pid, int depth) {
    Window rootReturn, parentReturn;
    Window* children = nullptr;
    unsigned int count = 0;
    Window found = 0;
    if (!XQueryTree(display, parent, &rootReturn, &parentReturn, &children, &count)) return 0;
    for (int i = static_cast<int>(count) - 1; i >= 0 && !found; i--) {
        XWindowAttributes attr;
        if (!XGetWindowAttributes(display, children[i], &attr) || attr.map_state != IsViewable) continue;
        if (windowPid(display, children[i]) == pid && attr.width >= 16 && attr.height >= 16) found = children[i];
        else if (depth < 2) found = findPidWindow(display, children[i], pid, depth + 1);
    }
    if (children) XFree(children);
    return found;
}

unsigned long findPlayerWindow(long pid, const std::vector<unsigned long>* before) {
    Display* display = XOpenDisplay(nullptr);
    if (!display) return 0;
    Window found = 0;
    withXErrorsTrapped(display, [&]() {
        Window root = DefaultRootWindow(display);
        found = findPidWindow(display, root, pid, 0);
        if (!found && before) {
            // a player that does not set _NET_WM_PID: the topmost new window
            Window rootReturn, parentReturn;
            Window* children = nullptr;
            unsigned int count = 0;
            if (XQueryTree(display, root, &rootReturn, &parentReturn, &children, &count)) {
                for (int i = static_cast<int>(count) - 1; i >= 0 && !found; i--) {
                    if (std::find(before->begin(), before->end(), children[i]) != before->end()) continue;
                    XWindowAttributes attr;
                    if (!XGetWindowAttributes(display, children[i], &attr)) continue;
                    if (attr.map_state != IsViewable || attr.width < 16 || attr.height < 16 || attr.c_class == InputOnly) continue;
                    found = children[i];
                }
                if (children) XFree(children);
            }
        }
        // on top of the editor (same display), so screen reads and the pointer reach it
        if (found) XRaiseWindow(display, found);
    });
    XCloseDisplay(display);
    return found;
}

bool playerWindowRect(unsigned long window, int& x, int& y, int& width, int& height) {
    Display* display = XOpenDisplay(nullptr);
    if (!display) return false;
    bool ok = false;
    withXErrorsTrapped(display, [&]() {
        XWindowAttributes attr;
        if (!XGetWindowAttributes(display, window, &attr)) return;
        Window child;
        XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &x, &y, &child);
        width = attr.width;
        height = attr.height;
        ok = true;
    });
    XCloseDisplay(display);
    return ok;
}

// ------------------------------------------------------------------ input: XTest (libXtst, loaded at run time), else XSendEvent

using FakeKeyFn = int (*)(Display*, unsigned int, int, unsigned long);
using FakeButtonFn = int (*)(Display*, unsigned int, int, unsigned long);
using FakeMotionFn = int (*)(Display*, int, int, int, unsigned long);

struct XTestApi {
    bool tried = false;
    FakeKeyFn key = nullptr;
    FakeButtonFn button = nullptr;
    FakeMotionFn motion = nullptr;
};

XTestApi& xtest() {
    static XTestApi api;
    if (!api.tried) {
        api.tried = true;
        void* lib = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL);
        if (!lib) lib = dlopen("libXtst.so", RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            api.key = reinterpret_cast<FakeKeyFn>(dlsym(lib, "XTestFakeKeyEvent"));
            api.button = reinterpret_cast<FakeButtonFn>(dlsym(lib, "XTestFakeButtonEvent"));
            api.motion = reinterpret_cast<FakeMotionFn>(dlsym(lib, "XTestFakeMotionEvent"));
            if (!api.key || !api.button || !api.motion) api.key = nullptr;
        }
    }
    return api;
}

struct PlayerInputSender {
    Display* display = nullptr;
    bool useXTest = false;
    bool focused = false;
    int pointerX = 0, pointerY = 0;          // window pixels
    std::set<unsigned int> keysDown;          // keycodes
    std::set<unsigned int> buttonsDown;
};

std::string playerInputUnsupported() {
    return std::string();
}

unsigned long playerKeysym(const std::string& rawName) {
    std::string name = rawName;
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'a' && c <= 'z') return XK_a + (c - 'a');
        if (c >= '0' && c <= '9') return XK_0 + (c - '0');
        bool shift = false;
        return playerCharKeysym(static_cast<unsigned char>(c), shift);
    }
    for (char& c : name) if (c == ' ' || c == '-') c = '_';
    if (name.rfind("key_", 0) == 0) name = name.substr(4);
    static const std::map<std::string, unsigned long> keys = {
        {"space", XK_space}, {"spacebar", XK_space}, {"escape", XK_Escape}, {"esc", XK_Escape},
        {"enter", XK_Return}, {"return", XK_Return}, {"tab", XK_Tab}, {"backspace", XK_BackSpace},
        {"insert", XK_Insert}, {"delete", XK_Delete}, {"del", XK_Delete},
        {"left", XK_Left}, {"right", XK_Right}, {"up", XK_Up}, {"down", XK_Down},
        {"left_arrow", XK_Left}, {"right_arrow", XK_Right}, {"up_arrow", XK_Up}, {"down_arrow", XK_Down},
        {"arrow_left", XK_Left}, {"arrow_right", XK_Right}, {"arrow_up", XK_Up}, {"arrow_down", XK_Down},
        {"page_up", XK_Page_Up}, {"pageup", XK_Page_Up}, {"page_down", XK_Page_Down}, {"pagedown", XK_Page_Down},
        {"home", XK_Home}, {"end", XK_End}, {"caps_lock", XK_Caps_Lock}, {"num_lock", XK_Num_Lock},
        {"scroll_lock", XK_Scroll_Lock}, {"print_screen", XK_Print}, {"pause", XK_Pause}, {"menu", XK_Menu},
        {"shift", XK_Shift_L}, {"left_shift", XK_Shift_L}, {"right_shift", XK_Shift_R},
        {"ctrl", XK_Control_L}, {"control", XK_Control_L}, {"left_ctrl", XK_Control_L}, {"left_control", XK_Control_L},
        {"right_ctrl", XK_Control_R}, {"right_control", XK_Control_R},
        {"alt", XK_Alt_L}, {"left_alt", XK_Alt_L}, {"right_alt", XK_Alt_R},
        {"super", XK_Super_L}, {"left_super", XK_Super_L}, {"right_super", XK_Super_R},
        {"apostrophe", XK_apostrophe}, {"comma", XK_comma}, {"minus", XK_minus}, {"period", XK_period},
        {"slash", XK_slash}, {"semicolon", XK_semicolon}, {"equal", XK_equal}, {"equals", XK_equal},
        {"left_bracket", XK_bracketleft}, {"backslash", XK_backslash}, {"right_bracket", XK_bracketright},
        {"grave_accent", XK_grave}, {"backquote", XK_grave},
        {"kp_decimal", XK_KP_Decimal}, {"kp_divide", XK_KP_Divide}, {"kp_multiply", XK_KP_Multiply},
        {"kp_subtract", XK_KP_Subtract}, {"kp_add", XK_KP_Add}, {"kp_enter", XK_KP_Enter}, {"kp_equal", XK_KP_Equal}
    };
    auto it = keys.find(name);
    if (it != keys.end()) return it->second;
    if (name.size() >= 2 && name.size() <= 3 && name[0] == 'f' && std::all_of(name.begin() + 1, name.end(), ::isdigit)) {
        const int n = std::stoi(name.substr(1));
        if (n >= 1 && n <= 24) return XK_F1 + (n - 1);
    }
    if ((name.rfind("kp_", 0) == 0 && name.size() == 4 && std::isdigit(static_cast<unsigned char>(name[3])))) {
        return XK_KP_0 + (name[3] - '0');
    }
    return 0;
}

unsigned long playerCharKeysym(uint32_t cp, bool& shift) {
    shift = false;
    if (cp >= 'a' && cp <= 'z') return XK_a + (cp - 'a');
    if (cp >= 'A' && cp <= 'Z') {
        shift = true;
        return XK_a + (cp - 'A');
    }
    if (cp >= '0' && cp <= '9') return XK_0 + (cp - '0');
    static const std::map<uint32_t, std::pair<unsigned long, bool>> chars = {
        {' ', {XK_space, false}}, {'\n', {XK_Return, false}}, {'\t', {XK_Tab, false}},
        {'-', {XK_minus, false}}, {'=', {XK_equal, false}}, {'[', {XK_bracketleft, false}}, {']', {XK_bracketright, false}},
        {';', {XK_semicolon, false}}, {'\'', {XK_apostrophe, false}}, {',', {XK_comma, false}}, {'.', {XK_period, false}},
        {'/', {XK_slash, false}}, {'\\', {XK_backslash, false}}, {'`', {XK_grave, false}},
        {'!', {XK_1, true}}, {'@', {XK_2, true}}, {'#', {XK_3, true}}, {'$', {XK_4, true}}, {'%', {XK_5, true}},
        {'^', {XK_6, true}}, {'&', {XK_7, true}}, {'*', {XK_8, true}}, {'(', {XK_9, true}}, {')', {XK_0, true}},
        {'_', {XK_minus, true}}, {'+', {XK_equal, true}}, {'{', {XK_bracketleft, true}}, {'}', {XK_bracketright, true}},
        {':', {XK_semicolon, true}}, {'"', {XK_apostrophe, true}}, {'<', {XK_comma, true}}, {'>', {XK_period, true}},
        {'?', {XK_slash, true}}, {'|', {XK_backslash, true}}, {'~', {XK_grave, true}}
    };
    auto it = chars.find(cp);
    if (it == chars.end()) return 0;
    shift = it->second.second;
    return it->second.first;
}

PlayerInputSender* openPlayerInput(std::string& method, std::string& error) {
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        error = "no X display (DISPLAY unset)";
        return nullptr;
    }
    auto* sender = new PlayerInputSender();
    sender->display = display;
    sender->useXTest = xtest().key != nullptr;
    method = sender->useXTest ? "xtest" : "xsendevent";
    return sender;
}

// The window's top-left on the root window
void windowOrigin(Display* display, Window window, int& x, int& y) {
    Window child;
    x = y = 0;
    XTranslateCoordinates(display, window, DefaultRootWindow(display), 0, 0, &x, &y, &child);
}

// XSendEvent fallback: a synthetic event to the window (some toolkits ignore those)
void sendSynthetic(PlayerInputSender* s, Window window, int type, unsigned int detail) {
    Display* d = s->display;
    int ox = 0, oy = 0;
    windowOrigin(d, window, ox, oy);
    XEvent event;
    std::memset(&event, 0, sizeof(event));
    unsigned int state = 0;
    for (unsigned int b : s->buttonsDown) if (b >= 1 && b <= 5) state |= (Button1Mask << (b - 1));
    if (type == KeyPress || type == KeyRelease) {
        XKeyEvent& e = event.xkey;
        e.type = type;
        e.display = d;
        e.window = window;
        e.root = DefaultRootWindow(d);
        e.time = CurrentTime;
        e.x = s->pointerX;
        e.y = s->pointerY;
        e.x_root = ox + s->pointerX;
        e.y_root = oy + s->pointerY;
        e.keycode = detail;
        e.state = state;
        e.same_screen = True;
        XSendEvent(d, window, True, type == KeyPress ? KeyPressMask : KeyReleaseMask, &event);
    } else if (type == ButtonPress || type == ButtonRelease) {
        XButtonEvent& e = event.xbutton;
        e.type = type;
        e.display = d;
        e.window = window;
        e.root = DefaultRootWindow(d);
        e.time = CurrentTime;
        e.x = s->pointerX;
        e.y = s->pointerY;
        e.x_root = ox + s->pointerX;
        e.y_root = oy + s->pointerY;
        e.button = detail;
        e.state = state;
        e.same_screen = True;
        XSendEvent(d, window, True, type == ButtonPress ? ButtonPressMask : ButtonReleaseMask, &event);
    } else {
        XMotionEvent& e = event.xmotion;
        e.type = MotionNotify;
        e.display = d;
        e.window = window;
        e.root = DefaultRootWindow(d);
        e.time = CurrentTime;
        e.x = s->pointerX;
        e.y = s->pointerY;
        e.x_root = ox + s->pointerX;
        e.y_root = oy + s->pointerY;
        e.state = state;
        e.same_screen = True;
        XSendEvent(d, window, True, PointerMotionMask, &event);
    }
}

std::string sendPlayerAction(PlayerInputSender* s, unsigned long window, const PlayerAction& action) {
    if (!s || !window) return "no player window";
    Display* d = s->display;
    std::string error;
    withXErrorsTrapped(d, [&]() {
        XWindowAttributes attr;
        if (!XGetWindowAttributes(d, window, &attr)) {
            error = "the player window is gone";
            return;
        }
        if (!s->focused) {
            // keys go to the focused window, the pointer to the one under it
            XRaiseWindow(d, window);
            XSetInputFocus(d, window, RevertToParent, CurrentTime);
            s->focused = true;
        }
        const XTestApi& api = xtest();
        switch (action.kind) {
            case PlayerAction::Move: {
                int px = static_cast<int>(std::lround(action.normalized ? action.x * attr.width : action.x));
                int py = static_cast<int>(std::lround(action.normalized ? action.y * attr.height : action.y));
                if (px < 0 || py < 0 || px >= attr.width || py >= attr.height) {
                    error = "point (" + std::to_string(px) + ", " + std::to_string(py) + ") is outside the player window (" +
                            std::to_string(attr.width) + "x" + std::to_string(attr.height) + ")";
                    return;
                }
                s->pointerX = px;
                s->pointerY = py;
                if (s->useXTest) {
                    int ox = 0, oy = 0;
                    windowOrigin(d, window, ox, oy);
                    api.motion(d, DefaultScreen(d), ox + px, oy + py, CurrentTime);
                } else {
                    sendSynthetic(s, window, MotionNotify, 0);
                }
                break;
            }
            case PlayerAction::KeyDown:
            case PlayerAction::KeyUp: {
                const unsigned int code = XKeysymToKeycode(d, static_cast<KeySym>(action.keysym));
                if (!code) {
                    error = "the X keyboard has no key for keysym " + std::to_string(action.keysym);
                    return;
                }
                const bool down = action.kind == PlayerAction::KeyDown;
                if (s->useXTest) api.key(d, code, down ? True : False, CurrentTime);
                else sendSynthetic(s, window, down ? KeyPress : KeyRelease, code);
                if (down) s->keysDown.insert(code);
                else s->keysDown.erase(code);
                break;
            }
            case PlayerAction::ButtonDown:
            case PlayerAction::ButtonUp: {
                const bool down = action.kind == PlayerAction::ButtonDown;
                if (s->useXTest) api.button(d, static_cast<unsigned int>(action.button), down ? True : False, CurrentTime);
                else sendSynthetic(s, window, down ? ButtonPress : ButtonRelease, static_cast<unsigned int>(action.button));
                if (down) s->buttonsDown.insert(static_cast<unsigned int>(action.button));
                else s->buttonsDown.erase(static_cast<unsigned int>(action.button));
                break;
            }
            case PlayerAction::ReleaseAll: {
                for (unsigned int code : s->keysDown) {
                    if (s->useXTest) api.key(d, code, False, CurrentTime);
                    else sendSynthetic(s, window, KeyRelease, code);
                }
                for (unsigned int b : s->buttonsDown) {
                    if (s->useXTest) api.button(d, b, False, CurrentTime);
                    else sendSynthetic(s, window, ButtonRelease, b);
                }
                s->keysDown.clear();
                s->buttonsDown.clear();
                break;
            }
            case PlayerAction::Screenshot:
                break;
        }
        XFlush(d);
    });
    return error;
}

void closePlayerInput(PlayerInputSender* s, unsigned long window) {
    if (!s) return;
    if (window && (!s->keysDown.empty() || !s->buttonsDown.empty())) {
        PlayerAction release;
        release.kind = PlayerAction::ReleaseAll;
        sendPlayerAction(s, window, release);
    } else if (s->useXTest) {
        // XTest keys are global: never leave one down on the display
        const XTestApi& api = xtest();
        for (unsigned int code : s->keysDown) api.key(s->display, code, False, CurrentTime);
        for (unsigned int b : s->buttonsDown) api.button(s->display, b, False, CurrentTime);
        XFlush(s->display);
    }
    XCloseDisplay(s->display);
    delete s;
}

}
}

#else

namespace jasperengine::editor::mcp {
namespace {

std::vector<unsigned long> listTopLevelWindows() {
    return {};
}

unsigned long findPlayerWindow(long, const std::vector<unsigned long>*) {
    return 0;
}

ScreenCapture captureWindow(unsigned long, int) {
    ScreenCapture capture;
    capture.note = "screenshots of a running player need X11 (Linux); only the log is available here";
    return capture;
}

bool playerWindowRect(unsigned long, int&, int&, int&, int&) {
    return false;
}

struct PlayerInputSender {};

std::string playerInputUnsupported() {
    return "input injection into a built player needs X11 (Linux)";
}

unsigned long playerKeysym(const std::string&) {
    return 0;
}

unsigned long playerCharKeysym(uint32_t, bool& shift) {
    shift = false;
    return 0;
}

PlayerInputSender* openPlayerInput(std::string&, std::string& error) {
    error = playerInputUnsupported();
    return nullptr;
}

std::string sendPlayerAction(PlayerInputSender*, unsigned long, const PlayerAction&) {
    return playerInputUnsupported();
}

void closePlayerInput(PlayerInputSender*, unsigned long) {}

}
}

#endif
