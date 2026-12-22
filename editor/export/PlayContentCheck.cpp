// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "export/PlayContentCheck.h"

#include "Out.h"
#include "Project.h"
#include "asset/AssetIndex.h"
#include "bundle/BundleDefinition.h"
#include "command/CommandHistory.h"
#include "command/type/AssetStrippingSettingsCmd.h"
#include "EditorHost.h"
#include "io/StrippedAssets.h"
#include "script/LuaBinding.h"
#include "util/FileUtils.h"

#include "lua.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <unordered_map>

using namespace jasperengine;
using namespace jasperengine::editor;
namespace fs = std::filesystem;

namespace {

    // FNV-1a, 64 bits: the plan key's parts
    struct PlayContentHash {
        uint64_t value = 1469598103934665603ULL;
        void add(const std::string& text) {
            for (unsigned char c : text) {
                value ^= c;
                value *= 1099511628211ULL;
            }
            value ^= 0xff;
            value *= 1099511628211ULL;
        }
        void add(uint64_t number) { add(std::to_string(number)); }
    };

    // the files the plan reads from disk rather than from the index: their size and time
    void playContentFileStamp(PlayContentHash& hash, const fs::path& file) {
        std::error_code ec;
        const uintmax_t size = fs::file_size(file, ec);
        hash.add(ec ? uint64_t(0) : (uint64_t)size);
        const fs::file_time_type time = fs::last_write_time(file, ec);
        hash.add(ec ? uint64_t(0) : (uint64_t)time.time_since_epoch().count());
    }

    // the Lua stack of the load when the main thread runs Lua now, else ""
    std::string playContentTraceback() {
        if (!LuaBinding::isLuaThread()) return std::string();
        lua_State* L = LuaBinding::getLuaState();
        lua_Debug ar;
        if (!L || !lua_getstack(L, 0, &ar) || !lua_checkstack(L, 2)) return std::string();
        luaL_traceback(L, L, nullptr, 0);
        size_t length = 0;
        const char* trace = lua_tolstring(L, -1, &length);
        std::string text(trace ? trace : "", trace ? length : 0);
        lua_pop(L, 1);
        return text;
    }

}

// The engine's view of the plan: asset-relative paths in, the reason a build leaves one out. Until
// the plan is ready it keeps each first load (and its Lua stack) and answers "" (R29)
class PlayContentCheck::Checker : public StrippedAssets::Checker {
public:
    Checker(PlayContentCheck* owner, std::string assetsDir, fs::path projectPath)
        : owner(owner), assetsDir(std::move(assetsDir)), projectPath(std::move(projectPath)) {}

    std::string reason(const std::string& assetPath) const override {
        std::shared_ptr<const AssetStrippingPlan> current;
        std::shared_ptr<BuildContentFilter> currentFilter;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!active) {
                pending.push_back({assetPath, playContentTraceback()});
                return std::string();
            }
            current = plan;
            currentFilter = filter;
        }
        return why(assetPath, current.get(), currentFilter.get());
    }

    void leftOut(const std::string& assetPath, const std::string& reason) override {
        owner->record(projectRelative(assetPath), reason, playContentTraceback());
    }

    // the plan is ready: the loads kept meanwhile are checked now, in the order they came
    void activate(std::shared_ptr<const AssetStrippingPlan> readyPlan, std::shared_ptr<BuildContentFilter> readyFilter) {
        std::vector<Pending> loads;
        {
            std::lock_guard<std::mutex> lock(mutex);
            plan = std::move(readyPlan);
            filter = std::move(readyFilter);
            active = true;
            loads.swap(pending);
        }
        for (const Pending& load : loads) {
            const std::string reason = why(load.path, plan.get(), filter.get());
            if (!reason.empty()) owner->record(projectRelative(load.path), reason, load.traceback);
        }
    }

private:
    struct Pending {
        std::string path;
        std::string traceback;
    };

    std::string projectRelative(const std::string& assetPath) const {
        return assetsDir.empty() ? assetPath : assetsDir + "/" + assetPath;
    }

    std::string why(const std::string& assetPath, const AssetStrippingPlan* current, BuildContentFilter* currentFilter) const {
        const std::string path = projectRelative(assetPath);
        // only files of the project: a pool id or a generated path is no asset a build copies
        std::error_code ec;
        if (!fs::is_regular_file(projectPath / FileUtils::pathFromUtf8(path), ec)) return std::string();
        std::string reason = current ? current->leftOutReason(path) : std::string();
        std::string profileWhy;
        if (reason.empty() && currentFilter && !currentFilter->empty() && currentFilter->excludes(path, &profileWhy))
            reason = "profile: " + currentFilter->profileName() + " (" + profileWhy + ")";
        return reason;
    }

    PlayContentCheck* owner;
    std::string assetsDir;
    fs::path projectPath;
    mutable std::mutex mutex;
    bool active = false;
    mutable std::vector<Pending> pending;
    std::shared_ptr<const AssetStrippingPlan> plan;
    std::shared_ptr<BuildContentFilter> filter;
};

// What a Play start leaves to the frames after it: the sources' stamps, then the plan when the key
// changed
struct PlayContentCheck::Prep {
    Project* project = nullptr;
    bool uncached = false;
    bool fastKeyed = false;
    std::string fastKey;
    bool sourcesListed = false;
    size_t nextStamp = 0;
    uint64_t stamps = PlayContentHash().value;
    bool keyed = false;
    std::string key;
    std::unique_ptr<AssetStrippingPlan::Builder> builder;
};

PlayContentCheck& PlayContentCheck::get() {
    static PlayContentCheck check;
    return check;
}

PlayContentCheck::PlayContentCheck() = default;
PlayContentCheck::~PlayContentCheck() = default;

bool PlayContentCheck::strips(Project& project) {
    const AssetStrippingSettings& settings = project.getAssetStripping();
    if (settings.mode == AssetStrippingMode::ReferencedOnly || !settings.exclude.empty()) return true;
    const std::shared_ptr<const BuildProfile> profile = buildprofiles::active(project.getProjectPath());
    return profile && (!profile->excludePaths.empty() || !profile->excludeLabels.empty());
}

std::string PlayContentCheck::fastKeyOf(Project& project) {
    PlayContentHash hash;
    hash.add(project.getAssetIndex().getVersion());
    hash.add(project.getAssetDatabase().getVersion());
    const AssetStrippingSettings& settings = project.getAssetStripping();
    hash.add(assetStrippingModeName(settings.mode));
    for (const std::string& glob : settings.alwaysInclude) hash.add("+" + glob);
    for (const std::string& glob : settings.exclude) hash.add("-" + glob);
    for (const SceneProject& scene : project.getScenes()) {
        if (!scene.inBuild) continue;
        // a scene never saved is planned from memory, and no edges of it are kept: never cached
        if (scene.filepath.empty() && scene.scene) return std::string();
        hash.add(FileUtils::pathToGenericUtf8(scene.filepath));
    }
    hash.add(buildprofiles::activeName(project.getProjectPath()));
    hash.add(buildprofiles::revision());
    // Refresh external changes before keying the bundle definitions and their Extra Paths.
    bundles::view(project.getProjectPath());
    hash.add(bundles::revision());
    // the documents' unsaved edits
    std::unordered_map<Guid, std::vector<DepEdge>> edges;
    project.collectMemoryEdges(edges);
    std::vector<std::string> lines;
    for (const auto& [referrer, list] : edges) {
        for (const DepEdge& edge : list) lines.push_back(referrer.str() + edge.target.str() + edge.targetPath + edge.field);
    }
    std::sort(lines.begin(), lines.end());
    for (const std::string& line : lines) hash.add(line);
    playContentFileStamp(hash, project.getProjectPath() / "project.yaml");
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash.value));
    return text;
}

bool PlayContentCheck::begin(Project& project, const std::string& sceneName) {
    editor::scheduler().cancel(frameTask);
    frameTask = TimerHandle();
    prep.reset();
    checker.reset();
    StrippedAssets::setCheck(nullptr);
    {
        std::lock_guard<std::mutex> lock(mutex);
        rows.clear();
        total = 0;
        checked = false;
        sessionScene = sceneName;
    }
    if (!strips(project)) return false;
    {
        std::lock_guard<std::mutex> lock(mutex);
        checked = true;
    }
    if (const std::shared_ptr<const BuildProfile> profile = buildprofiles::active(project.getProjectPath())) {
        // a profile's own stripping settings are its builds', not this check's (Risks)
        for (const char* key : {"player.asset_stripping", "player.always_include", "player.exclude_from_build"}) {
            if (profile->overrides.count(key)) {
                Out::info("Check Build Content in Play: the active Build Profile '%s' overrides %s; Play checks with the project's own setting", profile->name.c_str(), key);
                break;
            }
        }
    }
    prep = std::make_unique<Prep>();
    prep->project = &project;
    // a scene never saved is planned as Play starts, before the game changes it (and never cached)
    for (const SceneProject& scene : project.getScenes()) {
        if (scene.inBuild && scene.filepath.empty() && scene.scene) {
            prep->uncached = true;
            prep->builder = std::make_unique<AssetStrippingPlan::Builder>(project);
            break;
        }
    }
    checker = std::make_shared<Checker>(this, project.getAssetRoots().assetsDir, project.getProjectPath());
    StrippedAssets::setCheck(checker);
    frameTask = editor::scheduler().every(1.0, [this]() {
        if (step(kSliceMs)) editor::scheduler().cancel(frameTask);
    }, TimeDomain::Frames, TimerOpts{0, false, 0, "Check Build Content in Play"});
    return true;
}

bool PlayContentCheck::step(double budgetMs) {
    if (!prep) return true;
    Prep& p = *prep;
    Project& project = *p.project;
    const auto start = std::chrono::steady_clock::now();
    auto left = [&]() { return budgetMs - std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    if (!p.uncached && !p.fastKeyed) {
        p.fastKey = fastKeyOf(project);
        p.fastKeyed = true;
        if (left() <= 0) return false;
    }
    if (!p.keyed && !p.fastKey.empty()) {
        // the sources whose literals count: listed again only when the asset database changed
        if (!p.sourcesListed) {
            const uint64_t version = project.getAssetDatabase().getVersion();
            if (!sourcesKnown || sourcesVersion != version || sourcesProject != project.getProjectPath()) {
                sources.clear();
                const fs::path projectPath = project.getProjectPath();
                project.getAssetDatabase().forEachAsset([&](const AssetDatabase::AssetInfo& info) {
                    const bool source = info.type == AssetType::Script ||
                                        (info.type == AssetType::Data && FileUtils::pathFromUtf8(info.path).extension() == ".json");
                    if (source) sources.push_back(projectPath / FileUtils::pathFromUtf8(info.path));
                });
                sourcesVersion = version;
                sourcesProject = project.getProjectPath();
                sourcesKnown = true;
            }
            p.sourcesListed = true;
            if (left() <= 0) return false;
        }
        PlayContentHash hash{p.stamps};
        while (p.nextStamp < sources.size()) {
            hash.add(FileUtils::pathToGenericUtf8(sources[p.nextStamp]));
            playContentFileStamp(hash, sources[p.nextStamp]);
            p.nextStamp++;
            if (p.nextStamp % 32 == 0 && left() <= 0) {
                p.stamps = hash.value;
                return false;
            }
        }
        char text[17];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash.value));
        p.key = p.fastKey + text;
    }
    if (!p.keyed) {
        p.keyed = true;
        if (!plan || p.key.empty() || p.key != planKey) {
            if (!p.builder) p.builder = std::make_unique<AssetStrippingPlan::Builder>(project);
            if (left() <= 0) return false;
        }
    }
    if (p.builder) {
        if (!p.builder->step(std::max(left(), 0.0))) return false;
        plan = std::make_shared<const AssetStrippingPlan>(p.builder->take());
        planKey = p.key;
        planCount++;
        p.builder.reset();
    }
    std::shared_ptr<BuildContentFilter> filter;
    if (const std::shared_ptr<const BuildProfile> profile = buildprofiles::active(project.getProjectPath()))
        filter = std::make_shared<BuildContentFilter>(profile.get(), labelledAssetPaths(project));
    prep.reset();
    if (checker) checker->activate(plan, filter);
    return true;
}

bool PlayContentCheck::ready() const {
    return !prep;
}

void PlayContentCheck::end() {
    if (prep) step(std::numeric_limits<double>::infinity());
    editor::scheduler().cancel(frameTask);
    frameTask = TimerHandle();
    checker.reset();
    StrippedAssets::setCheck(nullptr);
}

bool PlayContentCheck::ran() const {
    std::lock_guard<std::mutex> lock(mutex);
    return checked;
}

std::vector<PlayContentLoad> PlayContentCheck::loads() const {
    std::lock_guard<std::mutex> lock(mutex);
    return rows;
}

size_t PlayContentCheck::count() const {
    std::lock_guard<std::mutex> lock(mutex);
    return total;
}

uint64_t PlayContentCheck::plansMade() const {
    return planCount;
}

void PlayContentCheck::record(const std::string& path, const std::string& reason, const std::string& traceback) {
    std::string scene;
    {
        std::lock_guard<std::mutex> lock(mutex);
        total++;
        scene = sessionScene;
        if (rows.size() < kMaxLoads) rows.push_back({path, reason, scene, traceback});
    }
    std::string message = std::string(PREFIX) + path + " is not in builds (" + reason + "): change " + settingFor(reason) + ". Scene \"" +
                          scene + "\"; ";
    message += traceback.empty() ? std::string("loaded by the engine.") : "loaded by Lua:\n" + traceback;
    Out::warning(message);
}

std::string PlayContentCheck::settingFor(const std::string& reason) {
    if (reason.rfind("excluded: ", 0) == 0)
        return "Exclude From Build (player.exclude_from_build: take " + reason.substr(10) + " off it)";
    if (reason.rfind("profile: ", 0) == 0)
        return "the active Build Profile's exclusions (edit_build_profile)";
    return "Always Include (player.always_include: add it)";
}

std::string PlayContentCheck::pathOfMessage(const std::string& message) {
    if (message.rfind(PREFIX, 0) != 0) return std::string();
    const size_t start = std::char_traits<char>::length(PREFIX);
    const size_t end = message.find(" is not in builds (", start);
    return end == std::string::npos ? std::string() : message.substr(start, end - start);
}

mcp::Json PlayContentCheck::rowsJson(size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex);
    mcp::Json out = mcp::Json::array();
    for (size_t i = 0; i < rows.size() && i < limit; i++)
        out.push_back({{"path", rows[i].path}, {"reason", rows[i].reason}, {"scene", rows[i].scene}, {"traceback", rows[i].traceback}});
    return out;
}

std::string PlayContentCheck::next(Project& project) const {
    std::vector<std::string> include = project.getAssetStripping().alwaysInclude;
    std::vector<std::string> others;
    {
        std::lock_guard<std::mutex> lock(mutex);
        for (const PlayContentLoad& row : rows) {
            if (row.reason == "unreferenced") {
                if (std::find(include.begin(), include.end(), row.path) == include.end()) include.push_back(row.path);
            } else if (std::find(others.begin(), others.end(), row.reason) == others.end()) {
                others.push_back(row.reason);
            }
        }
    }
    std::string text;
    if (include.size() != project.getAssetStripping().alwaysInclude.size()) {
        text = "Ship them: set_project_settings {\"values\": {\"player.always_include\": " + mcp::Json(include).dump() +
               "}} (or a folder glob such as \"assets/levels/**\"), then play again: the list is per session.";
    }
    for (const std::string& reason : others) text += (text.empty() ? "" : " ") + std::string("Left out by ") + reason + ": change " + settingFor(reason) + ".";
    return text;
}

bool PlayContentCheck::addToAlwaysInclude(Project& project, const std::string& projectRelative) {
    const AssetStrippingSettings& settings = project.getAssetStripping();
    const AssetStrippingSettings changed = withBuildGlob(settings, false, projectRelative, true);
    if (changed == settings) return false;
    return project.getProjectCommandHistory()->addCommandNoMerge(new AssetStrippingSettingsCmd(&project, changed, "Always Include in Build"));
}
