// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleSession.h"

#include "BundleContentCipher.h"
#include "Engine.h"
#include "Log.h"
#include "System.h"
#include "io/ContentFiles.h"
#include "io/ResourcePack.h"
#include "io/UserDataOverride.h"
#include "io/watch/FileWatcher.h"
#include "io/AssetIOService.h"
#include "localization/Localization.h"
#include "manager/SceneManager.h"
#include "player/PlayerModules.h"
#include "pool/ShaderPool.h"
#include "script/LuaBinding.h"
#include "script/LuaReload.h"
#include "thread/ResourceProgress.h"
#include "serialization/CookedScene.h"
#include "texture/CookedTextures.h"

#include <algorithm>
#include <map>
#include <set>
#include <system_error>

namespace jasperengine::bundle {

namespace {

    constexpr const char* kRuntimeHookTag = "jasperengine.bundles";

    std::unique_ptr<BundleSession>& runtimeSessionSlot() {
        // (never destroyed: a read at process exit must not meet a freed session)
        static std::unique_ptr<BundleSession>* slot = new std::unique_ptr<BundleSession>();
        return *slot;
    }

    // what ended sessions published: a read on a worker may outlive endGame, so they go at the
    // next start; and the files Bundles.remove could not delete while they were open
    std::vector<std::unique_ptr<BundleContentLayer>>& runtimeRetiredLayers() {
        static auto* layers = new std::vector<std::unique_ptr<BundleContentLayer>>();
        return *layers;
    }

    std::vector<PendingRemoval>& runtimeRetiredRemovals() {
        static auto* files = new std::vector<PendingRemoval>();
        return *files;
    }

    // deletes the file of a removal while it is still that build (true: nothing left to do)
    bool runtimeRemoveIfSame(const PendingRemoval& removal) {
        std::error_code ec;
        const uint64_t size = std::filesystem::file_size(removal.path, ec);
        if (ec) return !std::filesystem::exists(removal.path, ec);
        BundlePack pack;
        const bool same = pack.openFile(removal.path) == PackStatus::Ok && pack.envelope().name == removal.id.name &&
                          static_cast<int64_t>(pack.envelope().buildStamp) == removal.id.stamp && size == removal.id.size;
        pack.close();
        if (!same) return true;
        std::filesystem::remove(removal.path, ec);
        return !ec;
    }

    uint64_t runtimeSessionCounter = 0;

    class RuntimeNoProjectKey final : public ContentKeyProvider {
    public:
        std::shared_ptr<const PackCipher> projectCipher(const PackKeyId&) const override { return nullptr; }
        std::shared_ptr<const PackCipher> catalogCipher() const override { return nullptr; }
        bool seal(std::string_view, std::string&, std::string& error) const override {
            error = "this game has no project content key to keep a key with (Protect Content): give the key at every start, without remember";
            return false;
        }
        bool unseal(std::string_view, std::string&) const override { return false; }
    };

    const ContentKeyProvider* runtimeKeyProvider = nullptr;

    // R21: the copy of a Lua file the scripts of a bundle see, read from the bundle that holds it
    class RuntimeLuaViews final : public LuaContentViews {
    public:
        explicit RuntimeLuaViews(BundleSession& owner): session(owner) {}

        bool readLua(int viewBundle, const std::string& luaPath, LuaChunkSource& out) override {
            const BundleTable& table = *session.table;
            const std::string key = ResourcePack::packKey("lua://" + luaPath);
            const ServedFile served = viewBundle >= 0 ? table.resolveLua(viewBundle, key) : table.find(key);
            if (!served) return false;
            std::vector<unsigned char> bytes;
            if (!session.layers.back()->readCopy(served.bundle, key, bytes)) return false;
            out.bundle = served.bundle;
            out.identity = key + "#";
            out.identity.append(table.luaHash(key, served));
            out.bytes.assign(bytes.begin(), bytes.end());
            return true;
        }

        int bundleOfScene(uint32_t sceneId) override {
            const ServedScene* scene = session.table->findScene(sceneId);
            return scene ? scene->bundle : -1;
        }

        uint64_t generation() override { return session.luaGeneration; }

    private:
        BundleSession& session;
    };

    std::string runtimePlatformName() {
        switch (Engine::getPlatform()) {
            case Platform::MacOS: return "macos";
            case Platform::iOS: return "ios";
            case Platform::Web: return "web";
            case Platform::Android: return "android";
            case Platform::Linux: return "linux";
            case Platform::Windows: return "windows";
        }
        return "linux";
    }

    std::string runtimeBackendName() {
        switch (Engine::getGraphicBackend()) {
            case GraphicBackend::GLCORE: return "glcore";
            case GraphicBackend::GLES3: return "gles3";
            case GraphicBackend::D3D11: return "d3d11";
            case GraphicBackend::METAL: return "metal";
            case GraphicBackend::VULKAN: return "vulkan";
            case GraphicBackend::WGPU: return "wgpu";
        }
        return "glcore";
    }

    // R25: what this player runs
    PlayerCapabilities runtimeCapabilities(const BundleStartOptions& options) {
        PlayerCapabilities capabilities;
        capabilities.contentMajor = cook::FORMAT_MAJOR;
        capabilities.platform = runtimePlatformName();
        capabilities.shaderLanguage = ShaderPool::getShaderLangStr();
        capabilities.textureFamilies.push_back(CookedTextures::defaultFamily());
        capabilities.modules = player::builtModules();
        capabilities.hasScriptClass = options.hasScriptClass;
        return capabilities;
    }

    // data:// on the file system, as FileData::getSystemPath resolves it
    std::filesystem::path runtimeDataRoot() {
        const std::string& sandbox = getUserDataOverride();
        return watch::pathFromUtf8(sandbox.empty() ? System::instance().getUserDataPath() : sandbox);
    }

    std::string runtimeJoin(const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) out += (out.empty() ? "" : ", ") + name;
        return out;
    }

    std::string runtimeIdText(const BundleFileId& id) {
        return "'" + id.name + "' (build " + std::to_string(id.stamp) + ")";
    }

    BundleStateFile runtimeStateFile(const BundleFileCheck& check) {
        BundleStateFile file;
        file.id.name = check.envelope.name;
        file.id.stamp = static_cast<int64_t>(check.envelope.buildStamp);
        file.id.size = check.size;
        file.file = check.fileName;
        return file;
    }

    // R54: a remembered key opens the locked files of its name before the table is built; one
    // that opens none of them any more (a newer build under another key) is dropped
    void runtimeUnlockRemembered(BundleSession& session) {
        std::set<std::string> names;
        for (const SessionFile& file : session.files)
            if (file.check.status == kLocked) names.insert(file.check.envelope.name);
        for (const std::string& name : names) {
            std::optional<RememberedKey> remembered = session.state.rememberedKey(name, [](std::string_view sealed, std::string& plain) {
                return sessionContentKeys().unseal(sealed, plain);
            });
            if (!remembered) continue;
            CipherKey key{};
            bool opened = false;
            if (parseOwnKey(remembered->key, key)) {
                for (SessionFile& file : session.files) {
                    if (file.check.status != kLocked || file.check.envelope.name != name) continue;
                    BundleFileCheck attempt = file.check;
                    if (unlockBundleFile(attempt, key)) {
                        file.check = std::move(attempt);
                        opened = true;
                    }
                }
            }
            wipe(key);
            wipe(std::span<uint8_t>(reinterpret_cast<uint8_t*>(remembered->key.data()), remembered->key.size()));
            if (!opened) {
                session.state.forgetKey(name);
                Log::warn("Bundles: the key kept for bundle '%s' does not open its file any more: it is locked until the game gives its key again",
                          name.c_str());
            }
        }
    }

    void runtimeHookScriptError() {
        BundleRuntime::scriptError(Engine::getUnscaledTime());
    }

    void runtimeAddHooks() {
        Engine::onSceneLoaded.add(kRuntimeHookTag, std::function<void()>([]() { BundleRuntime::startSceneLoaded(Engine::getUnscaledTime()); }));
        Engine::onPostUpdate.add(kRuntimeHookTag, std::function<void()>([]() { BundleRuntime::tick(Engine::getUnscaledTime()); }));
        Engine::onPause.add(kRuntimeHookTag, std::function<void()>([]() { BundleRuntime::suspend(); }));
        Engine::onResume.add(kRuntimeHookTag, std::function<void()>([]() { BundleRuntime::resume(); }));
        Engine::onShutdown.add(kRuntimeHookTag, std::function<void()>([]() { BundleRuntime::cleanExit(); }));
        LuaBinding::setScriptErrorObserver(&runtimeHookScriptError);
    }

    void runtimeRemoveHooks() {
        Engine::onSceneLoaded.remove(kRuntimeHookTag);
        Engine::onPostUpdate.remove(kRuntimeHookTag);
        Engine::onPause.remove(kRuntimeHookTag);
        Engine::onResume.remove(kRuntimeHookTag);
        Engine::onShutdown.remove(kRuntimeHookTag);
        LuaBinding::setScriptErrorObserver(nullptr);
    }

    player::GameScene runtimeGameScene(const BundleScene& scene) {
        player::GameScene out;
        out.id = scene.id;
        out.name = scene.name;
        out.file = scene.file;
        out.involved = scene.involved;
        out.active = scene.active;
        return out;
    }

    player::GamePrefab runtimeGamePrefab(const BundlePrefab& prefab) {
        player::GamePrefab out;
        out.guid = prefab.guid;
        out.name = prefab.name;
        out.file = prefab.file;
        return out;
    }

    void runtimeLogStart(const BundleSession& session) {
        const BundleTable& table = *session.table;
        std::string active;
        for (size_t i = 0; i < table.candidates().size(); i++) {
            if (table.statuses()[i].status != BundleStatus::Active) continue;
            const BundleCandidate& candidate = table.candidates()[i];
            active += (active.empty() ? "" : ", ") + candidate.manifest->name + " " + std::to_string(candidate.manifest->buildStamp) +
                      (candidate.source == BundleSource::Embedded ? " (embedded)" : " (file)");
        }
        Log::print("Bundles: %zu embedded, %zu files in %s; active: %s", session.embedded.manifests.size(), session.files.size(),
                   watch::pathToUtf8(session.folder).c_str(), active.empty() ? "none" : active.c_str());
        for (const SessionFile& file : session.files) {
            if (!file.check.ok()) {
                Log::warn("Bundles: %s %s", file.check.status.c_str(), file.check.reason.c_str());
                continue;
            }
            if (file.candidate < 0) continue;
            const CandidateStatus& status = table.statuses()[size_t(file.candidate)];
            if (status.status != BundleStatus::Active && status.status != BundleStatus::Superseded)
                Log::warn("Bundles: %s %s: %s", statusName(status.status), file.check.fileName.c_str(), status.reason.c_str());
        }
    }

}

BundleSession* bundleSession() {
    return runtimeSessionSlot().get();
}

void setContentKeyProvider(const ContentKeyProvider* provider) {
    runtimeKeyProvider = provider;
}

const ContentKeyProvider& sessionContentKeys() {
    static const RuntimeNoProjectKey none;
    return runtimeKeyProvider ? *runtimeKeyProvider : none;
}

bool sessionHasProjectKey() {
    return runtimeKeyProvider != nullptr && runtimeKeyProvider->catalogCipher() != nullptr;
}

const PlayerCapabilities& sessionCapabilities(BundleSession& session) {
    // Android opens just one index. Startup can precede graphics setup, so check the
    // loader again when comparing or mounting a download in the running game.
    if (session.capabilities.platform == "android")
        session.capabilities.textureFamilies = {CookedTextures::activeFamily()};
    return session.capabilities;
}

BundleVerifyOptions sessionVerifyOptions(const BundleSession& session) {
    BundleVerifyOptions options;
    options.publicKeys = session.embedded.publicKeys;
    options.allowUnsigned = session.options.allowUnsigned;
    options.projectCipher = [](const PackKeyId& id) { return sessionContentKeys().projectCipher(id); };
    return options;
}

std::string sessionDataPath(const std::string& fileName) {
    return std::string(Bundles::DIRECTORY) + fileName;
}

bool sessionBundlePath(const BundleSession& session, const std::string& path, std::filesystem::path& out) {
    const std::string prefix = Bundles::DIRECTORY;
    if (path.rfind(prefix, 0) != 0) return false;
    const std::string name = path.substr(prefix.size());
    if (name.size() <= 8 || name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
        name.compare(name.size() - 8, 8, ".jbundle") != 0 || name.rfind("..", 0) == 0)
        return false;
    out = session.folder / watch::pathFromUtf8(name);
    return true;
}

bool sessionDataFile(const BundleSession& session, const std::string& path, std::filesystem::path& out) {
    if (path.rfind("data://", 0) != 0) return false;
    const std::string rest = path.substr(7);
    if (rest.empty()) return false;
    // a path of the data folder, never one above it
    size_t start = 0;
    while (start <= rest.size()) {
        const size_t end = rest.find_first_of("/\\", start);
        const std::string part = rest.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (part == "..") return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    out = session.folder.parent_path() / watch::pathFromUtf8(rest);
    return true;
}

void sessionSyncData() {
    // the web's data:// is IndexedDB, written back by this (a no-op elsewhere)
    if (System::hasInstance()) System::instance().syncFileSystem();
}

void sessionPublish(BundleSession& session, BundleTable next) {
    auto table = std::make_shared<const BundleTable>(std::move(next));
    session.table = table;
    session.packs.resize(table->candidates().size());
    std::vector<std::shared_ptr<const BundlePack>> open(table->candidates().size());
    for (size_t i = 0; i < open.size(); i++)
        if (session.packs[i] && table->statuses()[i].status == BundleStatus::Active) open[i] = session.packs[i];
    auto layer = std::make_unique<BundleContentLayer>(table, std::move(open), session.corruption);
    // R34, R35: while no file serves anything (nor hides the build's older copies) the build
    // reads as it always did, through no layer
    if (layer->fileServedCount() > 0 || layer->hiddenCount() > 0 || session.layerInstalled) {
        ResourcePack::setContentLayer(layer.get());
        session.layerInstalled = true;
    }
    // R21: the Lua views from the start of a game with bundles, embedded ones only included: a
    // module loaded before the views were installed would stay one plain instance for every
    // bundle, and a bundle mounted later could not get its own copy of it
    if (!session.luaViews) {
        session.luaViews = std::make_unique<RuntimeLuaViews>(session);
        setLuaContentViews(session.luaViews.get());
    }
    session.layers.push_back(std::move(layer));
    session.luaGeneration++;
}

namespace {

    // a mounted file joins the session's files (in place of an earlier check of the same path);
    // null when it is not a candidate (the result says why), else its entry and its candidate
    SessionFile* runtimeJoinFile(BundleSession& session, BundleFileCheck check, BundleMountResult& result, BundleCandidate& candidate) {
        result.name = check.name();
        result.stamp = static_cast<int64_t>(check.stamp());
        size_t index = session.files.size();
        for (size_t i = 0; i < session.files.size(); i++)
            if (session.files[i].check.path == check.path) index = i;
        if (index == session.files.size()) session.files.emplace_back();
        SessionFile& file = session.files[index];
        file.check = std::move(check);
        file.removed = false;
        file.replacedByApp = false;
        if (!file.check.ok()) {
            result.status = file.check.status;
            result.error = {file.check.status, file.check.reason};
            return nullptr;
        }
        candidate.manifest = file.check.manifest;
        candidate.source = BundleSource::File;
        candidate.path = watch::pathToUtf8(file.check.path);
        candidate.handle = index;
        candidate.disabled = session.stateInUse && session.state.status(runtimeStateFile(file.check).id) == Probation::Disabled;
        return &file;
    }

    bool runtimeNothingChanged(const TableDiff& diff) {
        return diff.changedLua.empty() && diff.changedFiles.empty() && diff.addedPaths.empty() && diff.removedPaths.empty() &&
               diff.changedViews.empty() && diff.addedScenes.empty() && diff.replacedScenes.empty() && diff.addedPrefabs.empty() &&
               diff.replacedPrefabs.empty() && diff.changedStringTables.empty() && !diff.settingsChanged && diff.becameActive.empty() &&
               diff.stoppedBeingActive.empty();
    }

    // "lua/shared/Economy.lua" -> "shared/Economy.lua", as require and the loader name it
    std::string runtimeLuaPath(const std::string& key) {
        return key.rfind("lua/", 0) == 0 ? key.substr(4) : key;
    }

    BundleReload runtimeReloadOf(const lua_reload::Report& report) {
        BundleReload out;
        out.path = report.path;
        out.instances = report.instances;
        out.warnings = report.warnings;
        out.error = report.error;
        return out;
    }

    BundleStopped runtimeStoppedOf(const BundleTable& table, int bundle) {
        const BundleManifest& manifest = table.manifest(bundle);
        BundleStopped out;
        out.name = manifest.name;
        out.stamp = static_cast<int64_t>(manifest.buildStamp);
        out.reason = table.statuses()[size_t(bundle)].reason;
        for (const BundleScene& scene : manifest.scenes) {
            Scene* running = SceneManager::getScenePtr(scene.id);
            if (running && Engine::isSceneRunning(running)) out.runningScenes.push_back(scene.name);
        }
        return out;
    }

}

BundleMountResult sessionMount(BundleSession& session, BundleFileCheck check) {
    BundleMountResult result;
    BundleCandidate candidate;
    SessionFile* joined = runtimeJoinFile(session, std::move(check), result, candidate);
    if (!joined) return result;
    SessionFile& file = *joined;

    const BundleTable& current = *session.table;
    BundleTable next = current;
    const NextStartMount mounted = next.mountAtNextStart(std::move(candidate), sessionCapabilities(session));
    file.candidate = mounted.candidate;
    result.status = statusName(mounted.status);
    const bool wasActive = size_t(mounted.candidate) < current.statuses().size() &&
                           current.statuses()[size_t(mounted.candidate)].status == BundleStatus::Active;
    if (wasActive) return result;

    if (mounted.status == BundleStatus::Active) {
        session.packs.resize(next.candidates().size());
        session.packs[size_t(mounted.candidate)] = file.check.pack;
        sessionPublish(session, std::move(next));
        result.activated.push_back(result.name);
        // R17: its scenes and prefabs no active bundle had become loadable
        const BundleTable& table = *session.table;
        std::vector<player::GameScene> scenes;
        std::vector<player::GamePrefab> prefabs;
        for (const uint32_t id : mounted.addedScenes) {
            const ServedScene* scene = table.findScene(id);
            if (!scene) continue;
            scenes.push_back(runtimeGameScene(*scene->scene));
            result.scenes.push_back(scene->scene->name);
        }
        for (const std::string& guid : mounted.addedPrefabs)
            if (const ServedPrefab* prefab = table.findPrefab(guid)) prefabs.push_back(runtimeGamePrefab(*prefab->prefab));
        if (session.options.registerContent && (!scenes.empty() || !prefabs.empty())) session.options.registerContent(scenes, prefabs);
        if (!mounted.addedStringTables.empty()) BundleRuntime::applyLocalization(session.options.localization);
        Log::print("Bundles: mounted '%s' (build %lld): %zu new files, scenes: %s", result.name.c_str(), static_cast<long long>(result.stamp),
                   mounted.addedPaths.size(), result.scenes.empty() ? "none" : runtimeJoin(result.scenes).c_str());
        return result;
    }

    // not active now: the table records why (Bundles.list), the file is not read
    file.check.pack.reset();
    sessionPublish(session, std::move(next));
    if (mounted.restartRequired) {
        result.status = statusName(BundleStatus::PendingRestart);
        result.error = {"restart_required", mounted.reason};
    } else if (mounted.status == BundleStatus::PendingRestart) {
        result.waitingForRestart.push_back(result.name);
    } else if (mounted.status != BundleStatus::Superseded) {
        result.error = {statusName(mounted.status), mounted.reason};
    }
    Log::print("Bundles: mounting '%s' (build %lld): %s%s%s", result.name.c_str(), static_cast<long long>(result.stamp), result.status.c_str(),
               mounted.reason.empty() ? "" : ": ", mounted.reason.c_str());
    return result;
}

BundleMountResult sessionMountWhenMounted(BundleSession& session, BundleFileCheck check) {
    BundleMountResult result;
    BundleCandidate candidate;
    SessionFile* joined = runtimeJoinFile(session, std::move(check), result, candidate);
    if (!joined) return result;
    SessionFile& file = *joined;

    // the table a start with this file would build (R15 to R18, R21, R22)
    const std::shared_ptr<const BundleTable> before = session.table;
    BundleTable::Rebuild rebuild = BundleTable::mountWhenMounted(*before, std::move(candidate), sessionCapabilities(session));
    const TableDiff diff = std::move(rebuild.diff);
    const int mounted = rebuild.candidate;
    file.candidate = mounted;
    const CandidateStatus mountedStatus = rebuild.table.statuses()[size_t(mounted)];
    result.status = statusName(mountedStatus.status);
    if (mountedStatus.status != BundleStatus::Active && mountedStatus.status != BundleStatus::Superseded)
        result.error = {statusName(mountedStatus.status), mountedStatus.reason};
    const bool wasActive = size_t(mounted) < before->statuses().size() && before->statuses()[size_t(mounted)].status == BundleStatus::Active;
    // the same build again
    if (wasActive && runtimeNothingChanged(diff)) return result;

    // a file read from now on is open: the mounted one, and one an earlier mount left for the next
    // start (its pack closed then) that the table makes active now
    session.packs.resize(rebuild.table.candidates().size());
    if (mountedStatus.status == BundleStatus::Active) session.packs[size_t(mounted)] = file.check.pack;
    else if (!wasActive) file.check.pack.reset();
    for (const int bundle : diff.becameActive) {
        const BundleCandidate& entry = rebuild.table.candidates()[size_t(bundle)];
        if (entry.source != BundleSource::File || session.packs[size_t(bundle)]) continue;
        SessionFile& other = session.files[size_t(entry.handle)];
        if (!other.check.pack) {
            const BundleFileCheck again = checkBundleFile(other.check.path, sessionVerifyOptions(session));
            if (again.ok() && again.stamp() == other.check.stamp()) other.check.pack = again.pack;
            else Log::error("Bundles: %s cannot be opened again (%s): its files are not read this session", other.check.fileName.c_str(),
                            again.reason.c_str());
        }
        session.packs[size_t(bundle)] = other.check.pack;
    }

    // the bundles the new table refuses while they run, and what they still run
    std::vector<int> refusedNow;
    for (const int bundle : diff.stoppedBeingActive) {
        // (an older build of a name that became active is replaced, not refused)
        if (rebuild.table.statuses()[size_t(bundle)].status == BundleStatus::Superseded) continue;
        refusedNow.push_back(bundle);
        result.stopped.push_back(runtimeStoppedOf(rebuild.table, bundle));
    }
    for (const int bundle : diff.keptRefused) result.kept.push_back(runtimeStoppedOf(rebuild.table, bundle));
    std::vector<std::string> luaPaths;
    for (const std::string& key : diff.changedLua) luaPaths.push_back(runtimeLuaPath(key));
    for (const TableDiff::ViewChange& change : diff.changedViews) luaPaths.push_back(runtimeLuaPath(change.key));
    std::sort(luaPaths.begin(), luaPaths.end());
    luaPaths.erase(std::unique(luaPaths.begin(), luaPaths.end()), luaPaths.end());
    if (!refusedNow.empty()) {
        // a copy a refused bundle's scripts hold is not reloaded under them: a scene of it running
        // now keeps the code it runs, and the new copy waits for the next start
        auto refused = [&](int view) { return std::find(refusedNow.begin(), refusedNow.end(), view) != refusedNow.end(); };
        for (const LuaBinding::LuaCopy& copy : LuaBinding::getLuaCopies()) {
            const auto path = std::find(luaPaths.begin(), luaPaths.end(), copy.path);
            if (path == luaPaths.end() || (!refused(copy.chunkView) && std::none_of(copy.views.begin(), copy.views.end(), refused))) continue;
            luaPaths.erase(path);
            BundleReload kept;
            kept.path = copy.path;
            kept.error = "not reloaded: a bundle that stopped being active runs this copy (Bundles.list() says why); the new copy is used "
                         "from the next start";
            result.failedToReload.push_back(std::move(kept));
        }
    }
    std::vector<uint32_t> goneScenes;
    for (const ServedScene& scene : before->scenes())
        if (!rebuild.table.findScene(scene.scene->id)) goneScenes.push_back(scene.scene->id);

    result.replaced = diff.changedFiles;
    result.replaced.insert(result.replaced.end(), diff.changedLua.begin(), diff.changedLua.end());
    std::sort(result.replaced.begin(), result.replaced.end());
    sessionPublish(session, std::move(rebuild.table));
    const BundleTable& table = *session.table;
    for (const int bundle : diff.becameActive) result.activated.push_back(table.manifest(bundle).name);

    // R17: the scenes and prefabs the new table serves in place of others, or that no one had
    std::vector<player::GameScene> scenes;
    std::vector<player::GamePrefab> prefabs;
    for (const std::vector<uint32_t>* ids : {&diff.addedScenes, &diff.replacedScenes}) {
        for (const uint32_t id : *ids) {
            const ServedScene* scene = table.findScene(id);
            if (!scene) continue;
            scenes.push_back(runtimeGameScene(*scene->scene));
            if (ids == &diff.addedScenes) result.scenes.push_back(scene->scene->name);
        }
    }
    for (const std::vector<std::string>* guids : {&diff.addedPrefabs, &diff.replacedPrefabs})
        for (const std::string& guid : *guids)
            if (const ServedPrefab* prefab = table.findPrefab(guid)) prefabs.push_back(runtimeGamePrefab(*prefab->prefab));
    if (session.options.registerContent && (!scenes.empty() || !prefabs.empty())) session.options.registerContent(scenes, prefabs);
    if (session.options.unregisterScenes && !goneScenes.empty()) session.options.unregisterScenes(goneScenes);

    // an asset nothing uses is read from its new copy at its next load; one in use keeps its old
    // copy until nothing does (the pools cannot drop one path's entry alone)
    const bool assets = !diff.changedFiles.empty() ||
                        std::any_of(diff.removedPaths.begin(), diff.removedPaths.end(), [](const std::string& key) { return key.rfind("lua/", 0) != 0; });
    if (assets) Engine::clearUnusedPools();

    // R19, R21: every module and attached script whose copy changed, in place
    if (!luaPaths.empty()) {
        std::vector<lua_reload::Report> reports;
        LuaBinding::reloadForContentChange(luaPaths, reports);
        for (const lua_reload::Report& report : reports) (report.keptOld ? result.failedToReload : result.reloaded).push_back(runtimeReloadOf(report));
    }

    // R18, R19: the settings that apply now, where a running game can take them
    bool texts = !diff.changedStringTables.empty();
    if (session.options.applySettings && (diff.settingsChanged || !diff.changedFiles.empty())) {
        static const nlohmann::json none;
        const int owner = table.settingsBundle();
        const bool fromFile = owner >= 0 && table.candidates()[size_t(owner)].source == BundleSource::File;
        const LiveSettings live = session.options.applySettings(fromFile ? table.manifest(owner).settings : none, diff.changedFiles);
        result.settingsWaitingForRestart = live.waitsForRestart;
        if (std::find(live.applied.begin(), live.applied.end(), "localization") != live.applied.end()) {
            session.options.localization = live.localization;
            texts = true;
        }
        // the game language is resolved again against the new default when the tables are set
        texts = texts || std::find(live.applied.begin(), live.applied.end(), "player.defaultLanguage") != live.applied.end();
    }
    if (texts) BundleRuntime::applyLocalization(session.options.localization);

    Log::print("Bundles: applied '%s' (build %lld) now: %s; %zu files changed, %zu added, %zu gone; %zu Lua files reloaded, %zu kept their old "
               "code; settings waiting for a restart: %s",
               result.name.c_str(), static_cast<long long>(result.stamp), result.status.c_str(), diff.changedFiles.size() + diff.changedLua.size(),
               diff.addedPaths.size(), diff.removedPaths.size(), result.reloaded.size(), result.failedToReload.size(),
               result.settingsWaitingForRestart.empty() ? "none" : runtimeJoin(result.settingsWaitingForRestart).c_str());
    for (const BundleReload& failed : result.failedToReload) Log::warn("Bundles: %s kept its old code: %s", failed.path.c_str(), failed.error.c_str());
    for (const BundleStopped& stopped : result.stopped)
        Log::warn("Bundles: '%s' (build %lld) stopped being active: %s%s%s", stopped.name.c_str(), static_cast<long long>(stopped.stamp),
                  stopped.reason.c_str(), stopped.runningScenes.empty() ? "" : "; still running on what it loaded: ",
                  runtimeJoin(stopped.runningScenes).c_str());
    return result;
}

namespace {

    bool runtimeReplacedByApp(const BundleTable& table, const SessionFile& file) {
        if (table.statuses()[size_t(file.candidate)].status != BundleStatus::Superseded) return false;
        const int active = table.activeOf(file.check.name());
        return active >= 0 && table.candidates()[size_t(active)].source == BundleSource::Embedded &&
               table.manifest(active).buildStamp >= file.check.stamp();
    }

}

void sessionHealthy(BundleSession& session, const HealthReport& report) {
    if (!report.completed) return;
    std::string names;
    for (const BundleFileId& id : report.healthy) names += (names.empty() ? "" : ", ") + runtimeIdText(id);
    if (!names.empty()) Log::print("Bundles: the start is healthy: %s left probation", names.c_str());
    if (!report.write.ok()) Log::warn("Bundles: %s: %s", kStateFileName, io::describeWriteError(report.write).c_str());
    // A live mount may have changed the winner in the meantime. Only retire the original
    // downloads still displaced by this app. sessionRemoveFile checks the build on disk.
    for (SessionFile& file : session.files) {
        if (file.replacedByApp && !file.removed && runtimeReplacedByApp(*session.table, file))
            sessionRemoveFile(session, file, false);
    }
    // A replacement may already be registered for the next start at a fallback's old path.
    // Match the startup identity before hiding the entry, then check the file on disk too.
    for (const BundleStateFile& old : report.deletableFiles) {
        for (SessionFile& file : session.files) {
            if (file.removed || file.check.fileName != old.file || runtimeStateFile(file.check).id != old.id) continue;
            sessionRemoveFile(session, file, false);
        }
    }
    sessionSyncData();
}

void sessionRemoveFile(BundleSession& session, SessionFile& file, bool mounted) {
    file.removed = true;
    const PendingRemoval removal{file.check.path, runtimeStateFile(file.check).id};
#if defined(_WIN32)
    // Windows deletes no open file: a mounted one goes when the game ends
    if (mounted) {
        session.removeAtEnd.push_back(removal);
        return;
    }
#endif
    // an open file is deleted at once elsewhere, its reads go on (R31: a mounted bundle stays
    // until the game ends)
    if (!mounted) file.check.pack.reset();
    if (!runtimeRemoveIfSame(removal)) session.removeAtEnd.push_back(removal);
}

BundleStart BundleRuntime::start(const BundleStartOptions& options) {
    BundleStart out;
    // what the session before the one ending now published is no longer read
    runtimeRetiredLayers().clear();
    end();
    for (auto it = runtimeRetiredRemovals().begin(); it != runtimeRetiredRemovals().end();)
        it = runtimeRemoveIfSame(*it) ? runtimeRetiredRemovals().erase(it) : it + 1;

    // R34: the one check a game without bundles makes
    if (!ContentFiles::exists("content://bundles/index.json")) return out;

    auto owned = std::make_unique<BundleSession>();
    BundleSession& session = *owned;
    session.id = ++runtimeSessionCounter;
    session.options = options;
    std::vector<std::string> problems;
    readEmbeddedBundles([](const std::string& relative, std::string& text) {
        std::vector<unsigned char> bytes;
        if (!ContentFiles::read("content://" + relative, bytes)) return false;
        text.assign(bytes.begin(), bytes.end());
        return true;
    }, session.embedded, problems);
    for (const std::string& problem : problems) Log::error("Bundles: %s", problem.c_str());
    session.capabilities = options.capabilities ? *options.capabilities : runtimeCapabilities(options);
    session.backend = options.capabilities ? std::string() : runtimeBackendName();
    session.folder = options.folder.empty() ? runtimeDataRoot() / "bundles" : options.folder;
    // what the game can download again stays out of the device's backups (iOS, macOS; Android's
    // manifest rules)
    if (System::hasInstance()) System::instance().excludeFromBackup(watch::pathToUtf8(session.folder));

    // R15, R28: every file, verified now (nothing is trusted from an earlier run)
    const BundleVerifyOptions verify = sessionVerifyOptions(session);
    for (const std::filesystem::path& path : listBundleFiles(session.folder)) {
        SessionFile file;
        file.check = checkBundleFile(path, verify);
        session.files.push_back(std::move(file));
    }

    // R30, R54: a game with bundle files keeps a state (a game without any never makes one)
    std::set<std::string> disabled;
    if (!session.files.empty()) {
        const StateLoad load = session.state.load(session.folder / kStateFileName);
        if (load.kind == StateLoad::Kind::Corrupt) Log::warn("Bundles: %s: %s", kStateFileName, load.message.c_str());
        session.stateInUse = true;
        runtimeUnlockRemembered(session);
        std::vector<BundleStateFile> present;
        for (const SessionFile& file : session.files)
            if (file.check.envelopeRead) present.push_back(runtimeStateFile(file.check));
        const StartCheck check = session.state.checkStart(present);
        for (const BundleFileId& id : check.failedInPreviousStart)
            Log::warn("Bundles: the last start with %s on probation did not end well: a failed start counts against it", runtimeIdText(id).c_str());
        for (const BundleFileId& id : check.disabledNow)
            Log::warn("Bundles: %s made the game fail to start twice: it is disabled, the build before it runs (Bundles.enable retries it)",
                      runtimeIdText(id).c_str());
        for (const BundleStateFile& file : check.disabled) disabled.insert(file.file);
    }

    std::vector<BundleCandidate> candidates;
    for (size_t i = 0; i < session.embedded.manifests.size(); i++) {
        BundleCandidate candidate;
        candidate.manifest = session.embedded.manifests[i];
        candidate.source = BundleSource::Embedded;
        candidate.handle = i;
        candidates.push_back(std::move(candidate));
    }
    for (size_t i = 0; i < session.files.size(); i++) {
        SessionFile& file = session.files[i];
        if (!file.check.ok() || !file.check.manifest) continue;
        BundleCandidate candidate;
        candidate.manifest = file.check.manifest;
        candidate.source = BundleSource::File;
        candidate.path = watch::pathToUtf8(file.check.path);
        candidate.handle = i;
        candidate.disabled = disabled.count(file.check.fileName) > 0;
        file.candidate = int(candidates.size());
        candidates.push_back(std::move(candidate));
    }
    BundleTable table = BundleTable::build(std::move(candidates), sessionCapabilities(session));
    session.packs.assign(table.candidates().size(), nullptr);
    std::vector<BundleStateFile> activeFiles;
    bool waitForCleanup = false;
    for (SessionFile& file : session.files) {
        if (file.candidate < 0) continue;
        if (table.statuses()[size_t(file.candidate)].status == BundleStatus::Active) {
            session.packs[size_t(file.candidate)] = file.check.pack;
            activeFiles.push_back(runtimeStateFile(file.check));
        } else {
            file.replacedByApp = runtimeReplacedByApp(table, file);
            if (file.replacedByApp) waitForCleanup = true;
            // superseded, disabled, refused: not read this session
            file.check.pack.reset();
        }
    }
    if (session.stateInUse) {
        const StartBegin begin = session.state.beginStart(activeFiles, waitForCleanup);
        if (!begin.write.ok()) Log::warn("Bundles: %s: %s", kStateFileName, io::describeWriteError(begin.write).c_str());
        std::string names;
        for (const BundleFileId& id : begin.onProbation) names += (names.empty() ? "" : ", ") + runtimeIdText(id);
        if (!names.empty()) Log::print("Bundles: on probation this start: %s", names.c_str());
        sessionSyncData();
    }
    sessionPublish(session, std::move(table));
    runtimeLogStart(session);

    // what runGame applies (R17, R18)
    const BundleTable& served = *session.table;
    out.active = true;
    const int settingsOwner = served.settingsBundle();
    if (settingsOwner >= 0 && served.candidates()[size_t(settingsOwner)].source == BundleSource::File)
        out.settings = served.manifest(settingsOwner).settings;
    for (const ServedScene& scene : served.scenes())
        if (served.candidates()[size_t(scene.bundle)].source == BundleSource::File) out.scenes.push_back(runtimeGameScene(*scene.scene));
    for (const ServedPrefab& prefab : served.prefabs())
        if (served.candidates()[size_t(prefab.bundle)].source == BundleSource::File) out.prefabs.push_back(runtimeGamePrefab(*prefab.prefab));
    out.startScene = served.startScene();

    if (options.engineHooks && session.stateInUse) runtimeAddHooks();
    runtimeSessionSlot() = std::move(owned);
    return out;
}

void BundleRuntime::end() {
    std::unique_ptr<BundleSession>& slot = runtimeSessionSlot();
    if (!slot) return;
    BundleSession& session = *slot;
    if (session.options.engineHooks && session.stateInUse) runtimeRemoveHooks();
    if (session.layerInstalled) ResourcePack::setContentLayer(nullptr);
    if (session.luaViews && luaContentViews() == session.luaViews.get()) setLuaContentViews(nullptr);
    for (std::unique_ptr<BundleContentLayer>& layer : session.layers) runtimeRetiredLayers().push_back(std::move(layer));
    // a deleted file a reader still holds open stays on Windows until the next start
    for (const PendingRemoval& removal : session.removeAtEnd)
        if (!runtimeRemoveIfSame(removal)) runtimeRetiredRemovals().push_back(removal);
    sessionSyncData();
    slot.reset();
}

bool BundleRuntime::active() {
    return bundleSession() != nullptr;
}

void BundleRuntime::applyLocalization(const std::string& manifestPath) {
    BundleSession* session = bundleSession();
    // without a bundle file the build's manifest holds every embedded bundle's tables
    if (!session || !session->layerInstalled || manifestPath.empty()) return;
    const BundleContentLayer& layer = *session->layers.back();
    const BundleTable& table = *session->table;
    const std::string key = ResourcePack::packKey(manifestPath);
    auto copyOf = [&](int bundle, LocalizationManifest& out) {
        std::vector<unsigned char> bytes;
        if (!layer.readCopy(bundle, key, bytes)) return false;
        return LocalizationManifest::fromJson(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), out, nullptr);
    };
    // R48, R18: the languages, the default and the fonts of the bundle whose settings apply
    LocalizationManifest composed;
    bool found = table.settingsBundle() >= 0 && copyOf(table.settingsBundle(), composed);
    if (!found) {
        std::vector<unsigned char> bytes;
        found = ContentFiles::read(manifestPath, bytes) &&
                LocalizationManifest::fromJson(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), composed, nullptr);
    }
    if (!found) {
        Log::warn("Bundles: no String Tables manifest %s in the active bundles: texts stay as they were", manifestPath.c_str());
        return;
    }
    // each namespace whole from the newest bundle that holds it
    std::map<int, LocalizationManifest> copies;
    for (const ServedStringTable& served : table.stringTables()) {
        auto it = copies.find(served.bundle);
        if (it == copies.end()) {
            LocalizationManifest copy;
            if (!copyOf(served.bundle, copy)) continue;
            it = copies.emplace(served.bundle, std::move(copy)).first;
        }
        for (const LocalizationNamespace& ns : it->second.namespaces) {
            if (ns.name != served.name) continue;
            auto known = std::find_if(composed.namespaces.begin(), composed.namespaces.end(),
                                      [&](const LocalizationNamespace& other) { return other.name == ns.name; });
            if (known != composed.namespaces.end()) *known = ns;
            else composed.namespaces.push_back(ns);
        }
    }
    Localization::setManifest(composed);
}

std::string BundleRuntime::loadInFlight() {
    // scripts and systems are mid-update: Lua reloaded under them, a pool entry dropped under them
    if (Engine::isFrameRunning()) return "a frame";
    // a scene reading its files would read some from the old copies and some from the new
    if (SceneManager::isFactoryRunning()) return "a scene being built";
    if (SceneManager::isLoading()) return "a scene load";
    if (SceneManager::isPreloading()) return "a scene preload";
    if (ResourceProgress::hasActiveBuilds()) {
        const ResourceBuildInfo build = ResourceProgress::getCurrentBuild();
        return "the load of " + ResourceProgress::getResourceTypeName(build.type) + " '" + build.name + "'";
    }
    const AssetIOService::IOStats reads = AssetIOService::instance().stats();
    if (!reads.inFlight.empty()) return "the read of " + reads.inFlight.front().path;
    return "";
}

void BundleRuntime::startSceneLoaded(double now) {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse || session->startSceneLoaded) return;
    session->startSceneLoaded = true;
    session->state.onStartSceneLoaded(now);
}

void BundleRuntime::tick(double now) {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse || !session->state.inWindow()) return;
    sessionHealthy(*session, session->state.tick(now));
}

void BundleRuntime::scriptError(double now) {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse || !session->state.inWindow()) return;
    const FailureReport report = session->state.onScriptError(now);
    if (report.counted.empty()) return;
    std::string names;
    for (const BundleFileId& id : report.counted) names += (names.empty() ? "" : ", ") + runtimeIdText(id);
    Log::warn("Bundles: a script error during the start counts a failed start against %s", names.c_str());
    for (const BundleFileId& id : report.disabled)
        Log::warn("Bundles: %s failed two starts: it is disabled from the next start (Bundles.enable retries it)", runtimeIdText(id).c_str());
    if (!report.write.ok()) Log::warn("Bundles: %s: %s", kStateFileName, io::describeWriteError(report.write).c_str());
    sessionSyncData();
}

void BundleRuntime::cleanExit() {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse) return;
    if (session->state.onCleanExit().changed) sessionSyncData();
}

void BundleRuntime::suspend() {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse) return;
    if (session->state.onSuspend().changed) sessionSyncData();
}

void BundleRuntime::resume() {
    BundleSession* session = bundleSession();
    if (!session || !session->stateInUse) return;
    if (session->state.onResume().changed) sessionSyncData();
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
