// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundlePlaySession.h"

#include "Log.h"
#include "Out.h"
#include "Project.h"
#include "asset/Guid.h"
#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleDefinition.h"
#include "bundle/BundleExport.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundlePlay.h"
#include "bundle/BundlePlayHost.h"
#include "bundle/BundleSources.h"
#include "io/ContentReads.h"
#include "io/ResourcePack.h"
#include "jobs/JobSystem.h"
#include "thread/MainThreadQueue.h"
#include "util/AssetDatabase.h"
#include "util/FileUtils.h"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <unordered_map>
#include <vector>

namespace jasperengine::editor {

namespace {

    namespace fs = std::filesystem;

    // a session's distinct files recorded, at most (a game opening thousands keeps the first)
    constexpr size_t kPlayTraceMaxRecorded = 4096;
    // the paths a Console warning names
    constexpr size_t kPlayTraceNamed = 5;

    bool sessionStartsWith(const std::string& text, const std::string& prefix) {
        return text.compare(0, prefix.size(), prefix) == 0;
    }

    // ---------------------------------------------------------------- the files a game may not open

    // R40: reads of the files only a not installed bundle holds fail for the game, as a player
    // without that bundle has no such file; the editor's own reads pass
    class PlayNotInstalledLayer final : public ResourcePack::ContentLayer {
    public:
        explicit PlayNotInstalledLayer(std::unordered_map<std::string, std::string> refused): messages(std::move(refused)) {}

        // Served: File::open then asks openRange, which refuses, and no loose file stands in
        Hit contains(std::string_view key) const override { return find(key) ? Hit::Served : Hit::Build; }
        Hit size(std::string_view key, uint64_t&) const override { return refuse(key); }
        Hit read(std::string_view key, std::vector<unsigned char>& out) const override {
            out.clear();
            return refuse(key);
        }
        Hit readOwned(std::string_view key, std::unique_ptr<unsigned char[]>&, unsigned int&) const override { return refuse(key); }
        Hit view(std::string_view key, std::span<const uint8_t>&) const override { return refuse(key); }
        Hit openRange(std::string_view key, std::shared_ptr<const ResourcePack::ContentRange>&) const override { return refuse(key); }
        void list(const std::string&, std::vector<ResourcePack::DirEntry>&) const override {}
        long readIndex(std::string_view, const std::function<void(const std::string&)>&) const override { return -1; }

    private:
        const std::string* find(std::string_view key) const {
            if (!jobs::threadMark()) return nullptr;
            const auto it = messages.find(std::string(key));
            return it == messages.end() ? nullptr : &it->second;
        }

        Hit refuse(std::string_view key) const {
            const std::string* message = find(key);
            if (!message) return Hit::Build;
            bool first = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                first = told.insert(std::string(key)).second;
            }
            // once per file, as a stripped asset's
            if (first) Log::warn("%s", message->c_str());
            return Hit::Failed;
        }

        std::unordered_map<std::string, std::string> messages;
        mutable std::mutex mutex;
        mutable std::set<std::string> told;
    };

    // ---------------------------------------------------------------- the Play trace's recorder

    // Fed from any thread (ContentReads); what the game opens, by bundle
    struct PlayTraceRecorder {
        std::mutex mutex;
        bool active = false;
        std::string projectRoot;                 // generic, no trailing slash
        std::string assetsPrefix;                // the assets root, project-relative ("" or "assets/")
        std::string luaPrefix;
        std::string bundle;                      // the loaded stack's ("" none: nothing recorded)
        std::string scene;
        std::map<std::string, std::map<std::string, std::string>> opened;   // bundle -> path -> scene
        size_t recorded = 0;

        // the project-relative path of a content file the game named; false for one outside the project
        bool projectRelative(const char* path, std::string& out) const {
            const std::string key = ResourcePack::packKey(path);
            if (sessionStartsWith(key, "assets/")) {
                out = assetsPrefix + key.substr(7);
            } else if (sessionStartsWith(key, "lua/")) {
                out = luaPrefix + key.substr(4);
            } else if (key.empty()) {
                std::string text = FileUtils::pathToGenericUtf8(FileUtils::pathFromUtf8(path).lexically_normal());
                if (!sessionStartsWith(text, projectRoot + "/")) return false;
                out = text.substr(projectRoot.size() + 1);
            } else {
                // content:// (cooked) is no project file
                return false;
            }
            return !out.empty() && !sessionStartsWith(out, ".jasperengine/");
        }
    };

    PlayTraceRecorder& playTraceRecorder() {
        static PlayTraceRecorder recorder;
        return recorder;
    }

    void playTraceOpened(const char* path) {
        // the editor's own reads (its UI, thumbnails) are not the game's
        if (!jobs::threadMark()) return;
        PlayTraceRecorder& recorder = playTraceRecorder();
        std::lock_guard<std::mutex> lock(recorder.mutex);
        if (!recorder.active || recorder.bundle.empty() || recorder.recorded >= kPlayTraceMaxRecorded) return;
        std::string relative;
        if (!recorder.projectRelative(path, relative)) return;
        if (recorder.opened[recorder.bundle].emplace(relative, recorder.scene).second) recorder.recorded++;
    }

    // ---------------------------------------------------------------- the session

    struct PlaySessionState {
        bool active = false;
        uint64_t id = 0;
        Project* project = nullptr;
        fs::path projectPath;
        fs::path dataFolder;                                  // data:// in this Play
        std::vector<bundle::Ed25519PublicKey> publicKeys;
        PlayBundleState state;
        std::set<uint32_t> hiddenScenes;                      // not registered: a not installed bundle's
        std::map<uint32_t, std::string> sceneBundle;          // a scene -> the bundle its stack's load is
        std::map<std::string, std::vector<std::string>> holdings;   // bundle -> files (when a bundle is marked)
        std::string assetsPrefix;
        std::string luaPrefix;
        // every layer this session installed: a reader on a worker may still use an older one
        std::vector<std::unique_ptr<PlayNotInstalledLayer>> layers;
    };

    PlaySessionState& playSession() {
        static PlaySessionState session;
        return session;
    }

    std::string sessionPrefixOf(const fs::path& root, const fs::path& projectPath) {
        const std::string relative = FileUtils::pathToGenericUtf8(root.lexically_normal().lexically_relative(projectPath.lexically_normal()));
        return relative.empty() || relative == "." ? std::string() : relative + "/";
    }

    // the pack keys a project file is read by in Play (an asset-relative path, a lua:// path)
    std::vector<std::string> sessionKeysOf(const PlaySessionState& session, const std::string& path) {
        std::vector<std::string> keys;
        if (sessionStartsWith(path, session.assetsPrefix)) keys.push_back("assets/" + path.substr(session.assetsPrefix.size()));
        if (sessionStartsWith(path, session.luaPrefix)) keys.push_back("lua/" + path.substr(session.luaPrefix.size()));
        return keys;
    }

    // the layer for what is not installed now (none when every bundle is)
    void sessionPublishLayer(PlaySessionState& session) {
        const std::map<std::string, std::string> files = bundleplay::notInstalledFiles(session.holdings, session.state.notInstalled());
        if (files.empty()) {
            if (!session.layers.empty()) ResourcePack::setContentLayer(nullptr);
            return;
        }
        std::unordered_map<std::string, std::string> refused;
        for (const auto& [path, bundle] : files)
            for (const std::string& key : sessionKeysOf(session, path)) refused.emplace(key, bundleplay::notInstalledMessage(path, bundle));
        session.layers.push_back(std::make_unique<PlayNotInstalledLayer>(std::move(refused)));
        ResourcePack::setContentLayer(session.layers.back().get());
    }

    // "data://<x>" on the file system; false for another path or one that leaves the folder
    bool sessionDataFile(const PlaySessionState& session, const std::string& path, fs::path& out) {
        if (!sessionStartsWith(path, "data://")) return false;
        const fs::path relative = FileUtils::pathFromUtf8(path.substr(7)).lexically_normal();
        if (relative.empty() || relative.is_absolute() || (relative.begin() != relative.end() && *relative.begin() == "..")) return false;
        out = session.dataFolder / relative;
        return true;
    }

    bool sessionBundleFile(const PlaySessionState& session, const std::string& path, fs::path& out) {
        if (!sessionDataFile(session, path, out)) return false;
        const fs::path relative = out.lexically_relative(session.dataFolder);
        auto it = relative.begin();
        return it != relative.end() && *it == "bundles" && std::distance(relative.begin(), relative.end()) == 2 && out.extension() == ".jbundle";
    }

    std::string sessionDataPathOf(const fs::path& file) {
        return std::string(Bundles::DIRECTORY) + FileUtils::pathToUtf8(file.filename());
    }

    bundle::BundleVerifyOptions sessionVerify(const PlaySessionState& session) {
        bundle::BundleVerifyOptions verify;
        verify.publicKeys = session.publicKeys;
        return verify;
    }

    // a checked file joins the Play (main thread)
    BundleMountResult sessionFinishMount(uint64_t sessionId, const bundle::BundleFileCheck& check) {
        BundleMountResult result;
        PlaySessionState& session = playSession();
        if (!session.active || session.id != sessionId) {
            result.error = {"not_available", "Play stopped before the mount finished: mount it again in the next Play"};
            return result;
        }
        result.name = check.name();
        result.stamp = static_cast<int64_t>(check.stamp());
        const PlayBundle* defined = check.envelopeRead ? session.state.find(check.name()) : nullptr;
        // an encrypted file of the project's content key: its signature is checked, its content is the project's
        const bool projectLocked = check.status == bundle::kLocked && defined && !defined->ownKey;
        if (!check.ok() && !projectLocked) {
            result.error = {check.status, check.reason};
            result.status = check.status;
            return result;
        }
        result = session.state.mount(check.name(), static_cast<int64_t>(check.stamp()), sessionDataPathOf(check.path));
        if (result.error || result.activated.empty()) return result;
        if (const PlayBundle* mounted = session.state.find(result.name)) {
            std::vector<uint32_t> loadable;
            for (uint32_t sceneId : mounted->sceneIds) {
                if (session.hiddenScenes.erase(sceneId)) loadable.push_back(sceneId);
            }
            session.project->registerPlayScenes(loadable);
        }
        sessionPublishLayer(session);
        Log::print("Bundles: '%s' mounted from %s (Play: its content is the project's)", result.name.c_str(), sessionDataPathOf(check.path).c_str());
        return result;
    }

    // what every mount checks before it reads the file
    bool sessionPrepareMount(const PlaySessionState& session, const std::string& path, const BundleMountOptions& options, fs::path& file,
                             bundle::BundleVerifyOptions& verify, BundleMountResult& result) {
        if (!options.apply.empty() && options.apply != "next_start" && options.apply != "when_mounted") {
            result.error = {"not_available", "apply is \"next_start\" or \"when_mounted\", not \"" + options.apply + "\""};
            return false;
        }
        if (!sessionBundleFile(session, path, file)) {
            result.error = {"not_in_bundle_directory", "'" + path + "' is not a .jbundle file of " + Bundles::DIRECTORY +
                                                           ": download it there (Http.download to " + Bundles::DIRECTORY + "<name>.jbundle)"};
            return false;
        }
        verify = sessionVerify(session);
        if (!options.key.empty()) {
            bundle::CipherKey key{};
            if (!bundle::parseOwnKey(options.key, key)) {
                result.error = {bundle::kBadKey, "a bundle's own key is 64 hex digits, as the export wrote it beside the bundle"};
                return false;
            }
            verify.ownKey = key;
            bundle::wipe(key);
        }
        return true;
    }

    // ---------------------------------------------------------------- the Bundles API in Play

    class PlayBundlesHost final : public bundle::BundlePlayHost {
    public:
        std::vector<BundleInfo> list() override { return playSession().state.list(); }

        BundleError info(const std::string& path, BundleFileInfo& out) override {
            out = BundleFileInfo();
            const PlaySessionState& session = playSession();
            fs::path file;
            if (!sessionDataFile(session, path, file))
                return {"not_in_bundle_directory", "Bundles.info reads a file of data:// ('" + path + "' is not one): download it to " +
                                                       std::string(Bundles::DIRECTORY)};
            const bundle::BundleFileCheck check = bundle::checkBundleFile(file, sessionVerify(session));
            if (!check.envelopeRead) return {check.status, check.reason};
            out.name = check.envelope.name;
            out.stamp = static_cast<int64_t>(check.envelope.buildStamp);
            out.platform = check.envelope.platform;
            out.shaderLanguage = check.envelope.shaderLanguage;
            out.downloadSize = check.size;
            const PlayBundle* defined = session.state.find(out.name);
            if (check.status == bundle::kLocked) {
                out.locked = true;
                out.compatible = defined && !defined->ownKey;
                out.reason = check.reason;
                return {};
            }
            if (!check.ok()) return {check.status, check.reason};
            out.version = check.manifest->version;
            out.data = check.manifest->data;
            for (const bundle::BundleScene& scene : check.manifest->scenes) out.scenes.push_back(scene.name);
            for (const auto& [key, entry] : check.manifest->files) out.unpackedSize += entry.size;
            out.compatible = defined != nullptr;
            if (!defined) out.reason = "the project has no bundle '" + out.name + "': Play mounts only the project's bundles";
            return {};
        }

        BundleError compare(const std::vector<uint8_t>& catalog, std::vector<BundleCompareRow>& rows) override {
            rows.clear();
            const PlaySessionState& session = playSession();
            bundle::CatalogReadOptions options;
            options.publicKeys = session.publicKeys;
            const bundle::CatalogReadResult read = bundle::readCatalogFile(catalog, options);
            if (!read.ok()) {
                std::string code = bundle::kCorrupt;
                if (read.status == bundle::CatalogFileStatus::BadSignature) code = bundle::kBadSignature;
                else if (read.status == bundle::CatalogFileStatus::Locked) code = bundle::kLocked;
                else if (read.status == bundle::CatalogFileStatus::NeedsAppUpdate) code = bundle::kNeedsAppUpdate;
                return {code, read.error};
            }
            const PlayBundleState& state = session.state;
            const bundle::CompatibilityCheck check = [&state](const bundle::CatalogEntry& entry) {
                bundle::Compatibility out;
                if (!state.find(entry.name)) {
                    out.code = bundle::Compatibility::Code::NeedsAppUpdate;
                    out.reason = "the project has no bundle '" + entry.name + "'";
                }
                return out;
            };
            // the content is the project's: the catalog's platform is not this editor's to refuse
            bundle::CompareTarget target;
            target.platform = read.catalog.platform;
            target.backend = read.catalog.backend;
            std::vector<bundle::CompareRow> compared;
            std::string error;
            if (!bundle::compare(read.catalog, target, state.device(), check, compared, error)) return {"wrong_platform", error};
            for (const bundle::CompareRow& row : compared) {
                BundleCompareRow out;
                out.name = row.name;
                out.file = row.file;
                out.version = row.version;
                out.downloadSize = row.downloadSize;
                out.unpackedSize = row.unpackedSize;
                out.sha256 = row.sha256;
                out.data = row.data;
                out.installedStamp = row.installedStamp;
                out.catalogStamp = row.catalogStamp;
                out.ownKey = row.ownKey;
                out.status = bundle::compareStatusName(row.status);
                out.code = row.status == bundle::CompareStatus::InstalledUnusable ? row.fileStatus : std::string(bundle::compatibilityCodeName(row.code));
                out.reason = row.reason;
                out.installedStatus = row.installedStatus;
                out.path = std::string(Bundles::DIRECTORY) + row.downloadFile;
                rows.push_back(std::move(out));
            }
            return {};
        }

        BundleError compareFile(const std::string& path, std::vector<BundleCompareRow>& rows) override {
            rows.clear();
            fs::path file;
            if (!sessionDataFile(playSession(), path, file))
                return {"not_in_bundle_directory", "Bundles.compare reads a catalog of data:// ('" + path + "' is not one)"};
            std::ifstream in(file, std::ios::binary);
            if (!in) return {bundle::kCorrupt, "the catalog " + path + " cannot be read: download it again"};
            const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            return compare(bytes, rows);
        }

        void mount(const std::string& path, const BundleMountOptions& options, Bundles::MountCallback callback) override {
            const PlaySessionState& session = playSession();
            BundleMountResult refused;
            fs::path file;
            bundle::BundleVerifyOptions verify;
            if (!sessionPrepareMount(session, path, options, file, verify, refused)) {
                MainThreadQueue::post([callback, refused]() {
                    if (callback) callback(refused);
                });
                return;
            }
            // R36: checked off the main thread, joined on it
            const uint64_t sessionId = session.id;
            jobs::enqueueDetached([file, verify, sessionId, callback]() {
                auto check = std::make_shared<bundle::BundleFileCheck>(bundle::checkBundleFile(file, verify));
                MainThreadQueue::post([check, sessionId, callback]() {
                    const BundleMountResult result = sessionFinishMount(sessionId, *check);
                    if (callback) callback(result);
                });
            }, jobs::Lane::Background, "bundle-play-mount");
        }

        BundleMountResult mountNow(const std::string& path, const BundleMountOptions& options) override {
            const PlaySessionState& session = playSession();
            BundleMountResult result;
            fs::path file;
            bundle::BundleVerifyOptions verify;
            if (!sessionPrepareMount(session, path, options, file, verify, result)) return result;
            return sessionFinishMount(session.id, bundle::checkBundleFile(file, verify));
        }

        BundleMountResult unlock(const std::string& name, const std::string& key, const BundleUnlockOptions& options,
                                 Bundles::MountCallback callback) override {
            BundleMountResult result = unlockNow(name, key, options);
            if (callback) MainThreadQueue::post([callback, result]() { callback(result); });
            return result;
        }

        // Play writes no key (options.remember has nothing to keep), and both Apply Updates modes are alike
        BundleMountResult unlockNow(const std::string& name, const std::string& key, const BundleUnlockOptions& options) {
            BundleMountResult result;
            result.name = name;
            const PlaySessionState& session = playSession();
            if (!options.apply.empty() && options.apply != "next_start" && options.apply != "when_mounted") {
                result.error = {"not_available", "apply is \"next_start\" or \"when_mounted\", not \"" + options.apply + "\""};
                return result;
            }
            bundle::BundleVerifyOptions verify = sessionVerify(session);
            bundle::CipherKey cipherKey{};
            if (!bundle::parseOwnKey(key, cipherKey)) {
                result.error = {bundle::kBadKey, "a bundle's own key is 64 hex digits, as the export wrote it beside the bundle"};
                return result;
            }
            verify.ownKey = cipherKey;
            bundle::wipe(cipherKey);
            // the newest file of that name
            std::optional<bundle::BundleFileCheck> newest;
            for (const fs::path& file : bundle::listBundleFiles(session.dataFolder / "bundles")) {
                bundle::BundleFileCheck check = bundle::checkBundleFile(file, verify);
                if (!check.envelopeRead || check.name() != name) continue;
                if (!newest || check.stamp() > newest->stamp()) newest = std::move(check);
            }
            if (!newest) {
                result.error = {"not_in_bundle_directory", "no file of bundle '" + name + "' is in " + std::string(Bundles::DIRECTORY) +
                                                               ": download it there, then Bundles.mount(path, {key = ...})"};
                return result;
            }
            return sessionFinishMount(session.id, *newest);
        }

        BundleError forget(const std::string&) override { return {}; }

        BundleError remove(const std::string& name) override {
            const PlaySessionState& session = playSession();
            bool any = false;
            for (const fs::path& file : bundle::listBundleFiles(session.dataFolder / "bundles")) {
                bool named = false;
                {
                    // (its pack closed before the file goes)
                    const bundle::BundleFileCheck check = bundle::checkBundleFile(file, sessionVerify(session));
                    named = check.envelopeRead && check.name() == name;
                }
                if (!named) continue;
                any = true;
                std::error_code ec;
                fs::remove(file, ec);
            }
            if (!any)
                return {"not_in_bundle_directory", "no file of bundle '" + name + "' is in " + std::string(Bundles::DIRECTORY) +
                                                       " (in Play a bundle not marked Simulate Not Installed is the project's content, with no file)"};
            return {};
        }

        BundleError enable(const std::string& name) override {
            return {"not_available", "Play has no startup protection: a bundle is never disabled in Play ('" + name +
                                         "' is as the project has it); Bundles.enable works in a built game"};
        }

        bool markHealthy() override { return false; }
    };

    PlayBundlesHost& playBundlesHost() {
        static PlayBundlesHost host;
        return host;
    }

    // the project's bundles as Play knows them: base, then each readable .bundle
    std::vector<PlayBundle> sessionBundlesOf(Project& project, const BundleRegistry& registry, std::map<uint32_t, std::string>& sceneBundle) {
        const AssetDatabase& database = project.getAssetDatabase();
        std::map<std::string, const SceneProject*> byGuid;
        for (const SceneProject& scene : project.getScenes()) {
            if (scene.filepath.empty()) continue;
            const Guid guid = database.getAssetGuid(scene.filepath);
            if (!guid.isNull()) byGuid[guid.str()] = &scene;
        }
        std::vector<PlayBundle> out;
        for (const std::string& name : registry.names()) {
            PlayBundle bundle;
            bundle.name = name;
            const BundleEntry* entry = name == BundleDefinition::BASE ? nullptr : bundles::find(registry.entries(), name);
            if (entry) {
                if (!entry->readable) continue;
                for (const auto& [key, value] : entry->definition.data) bundle.data[key] = value;
                bundle.ownKey = entry->definition.key == BundleKey::Own;
            }
            std::set<uint32_t> held;
            for (const std::string& guid : registry.scenesOf(name)) {
                const auto found = byGuid.find(Guid::parse(guid).str());
                if (found == byGuid.end()) continue;
                bundle.scenes.push_back(found->second->name);
                // a load of the scene's stack is its bundle's; a child scene too when no other bundle names it
                sceneBundle[found->second->id] = name;
                std::vector<uint32_t> involved;
                project.collectInvolvedScenesForExport(found->second->id, involved);
                held.insert(involved.begin(), involved.end());
            }
            bundle.sceneIds.assign(held.begin(), held.end());
            out.push_back(std::move(bundle));
        }
        for (const PlayBundle& bundle : out)
            for (uint32_t sceneId : bundle.sceneIds) sceneBundle.try_emplace(sceneId, bundle.name);
        return out;
    }

    // what each bundle holds now, project-relative (main thread: the closure, without the shader keys)
    std::map<std::string, std::vector<std::string>> sessionHoldings(Project& project) {
        BundleClosureInput input = bundles::closureInput(project, bundles::view(project.getProjectPath()), nullptr, std::nullopt);
        input.shaderKeys = false;
        const BundleClosure closure = computeBundleClosure(project, input);
        std::map<std::string, std::vector<std::string>> holdings;
        for (const BundleContents& contents : closure.bundles) {
            std::vector<std::string>& files = holdings[contents.name];
            for (const BundleContentFile& file : contents.files) files.push_back(file.path);
        }
        return holdings;
    }

    void sessionSetAttribution(const std::string& bundle, const std::string& scene) {
        PlayTraceRecorder& recorder = playTraceRecorder();
        std::lock_guard<std::mutex> lock(recorder.mutex);
        recorder.bundle = bundle;
        recorder.scene = scene;
    }

    // R41 at Stop: what each bundle's scenes opened that it does not hold, into the Console and the trace
    void sessionReportTrace(Project& project, const std::map<std::string, std::map<std::string, std::string>>& opened) {
        const fs::path projectPath = project.getProjectPath();
        std::map<std::string, std::set<std::string>> held;
        for (auto& [bundle, files] : sessionHoldings(project)) held[bundle] = std::set<std::string>(files.begin(), files.end());
        auto stillMissing = [&](const std::string& bundle, const std::string& path) {
            const auto found = held.find(bundle);
            std::error_code ec;
            return found != held.end() && !found->second.count(path) && fs::is_regular_file(projectPath / FileUtils::pathFromUtf8(path), ec);
        };
        PlayTrace trace = PlayTrace::load(projectPath);
        bool changed = trace.prune(stillMissing);
        for (const auto& [bundle, files] : opened) {
            std::vector<PlayTraceEntry> missing;
            for (const auto& [path, scene] : files)
                if (stillMissing(bundle, path)) missing.push_back({path, scene});
            if (missing.empty()) continue;
            changed = trace.merge(bundle, missing) || changed;
            std::string named;
            for (size_t i = 0; i < missing.size() && i < kPlayTraceNamed; i++) named += (i ? ", " : "") + missing[i].path;
            if (missing.size() > kPlayTraceNamed) named += ", ...";
            Out::warning("Play trace: bundle '%s' opened %zu file(s) it does not hold: %s. A build of the bundle would not have them: Build "
                         "Settings > Bundles > %s > Warnings > Add To Extra Paths",
                         bundle.c_str(), missing.size(), named.c_str(), bundle.c_str());
        }
        if (!changed) return;
        const io::WriteResult written = trace.save(projectPath);
        if (!written.ok()) Out::warning("Play trace: not kept: %s", written.message.c_str());
    }

    void sessionClose(PlaySessionState& session) {
        ContentReads::setObserver(nullptr);
        bundle::setBundlePlayHost(nullptr);
        if (!session.layers.empty() && ResourcePack::contentLayer() == session.layers.back().get()) ResourcePack::setContentLayer(nullptr);
        session.active = false;
        session.id++;
        session.project = nullptr;
        session.state = PlayBundleState();
        session.hiddenScenes.clear();
        session.sceneBundle.clear();
        session.holdings.clear();
    }

}

// ---------------------------------------------------------------- the session's calls

void bundleplay::begin(Project& project, uint32_t playedSceneId) {
    PlaySessionState& session = playSession();
    if (session.active) sessionClose(session);
    // the layers of an earlier Play: nothing reads through them any more
    session.layers.clear();

    const fs::path projectPath = project.getProjectPath();
    const bool definesBundles = !bundles::view(projectPath).empty();
    // a game without bundles answers not_available, as its build would; nothing else runs
    if (!definesBundles && !bundlekeys::hasSigningKey(projectPath)) return;

    session.active = true;
    session.project = &project;
    session.projectPath = projectPath;
    session.dataFolder = project.getUserDataPath();
    session.publicKeys = bundlekeys::publicKeys(projectPath);
    session.assetsPrefix = sessionPrefixOf(project.getAssetsPath(), projectPath);
    session.luaPrefix = sessionPrefixOf(project.getLuaPath(), projectPath);

    const BundleRegistry registry(project);
    std::vector<PlayBundle> defined = sessionBundlesOf(project, registry, session.sceneBundle);
    std::set<std::string> notInstalled;
    for (const std::string& name : simulatedNotInstalled(projectPath)) {
        const bool known = std::any_of(defined.begin(), defined.end(), [&name](const PlayBundle& bundle) { return bundle.name == name; });
        if (known && name != BundleDefinition::BASE) notInstalled.insert(name);
    }
    // Play plays the scene it was asked to: its bundle counts as installed
    const auto played = session.sceneBundle.find(playedSceneId);
    if (played != session.sceneBundle.end() && notInstalled.erase(played->second))
        Out::warning("Play started in a scene of bundle '%s', which Simulate Not Installed marks: it counts as installed in this Play",
                     played->second.c_str());

    std::set<uint32_t> installedScenes;
    for (const PlayBundle& bundle : defined)
        if (!notInstalled.count(bundle.name)) installedScenes.insert(bundle.sceneIds.begin(), bundle.sceneIds.end());
    for (const PlayBundle& bundle : defined) {
        if (!notInstalled.count(bundle.name)) continue;
        for (uint32_t sceneId : bundle.sceneIds)
            if (!installedScenes.count(sceneId)) session.hiddenScenes.insert(sceneId);
    }
    session.state = PlayBundleState(std::move(defined), notInstalled, static_cast<int64_t>(std::time(nullptr)),
                                    project.getApplicationSettings().version);
    // the closure only when a bundle is marked: before the game's first frame
    if (!notInstalled.empty()) {
        session.holdings = sessionHoldings(project);
        sessionPublishLayer(session);
    }
    bundle::setBundlePlayHost(&playBundlesHost());

    // R41: the trace runs while the project defines a bundle
    if (!definesBundles) return;
    {
        PlayTraceRecorder& recorder = playTraceRecorder();
        std::lock_guard<std::mutex> lock(recorder.mutex);
        recorder.active = true;
        recorder.projectRoot = FileUtils::pathToGenericUtf8(projectPath.lexically_normal());
        while (!recorder.projectRoot.empty() && recorder.projectRoot.back() == '/') recorder.projectRoot.pop_back();
        recorder.assetsPrefix = session.assetsPrefix;
        recorder.luaPrefix = session.luaPrefix;
        recorder.opened.clear();
        recorder.recorded = 0;
    }
    sceneLoading(project, playedSceneId);
    ContentReads::setObserver(&playTraceOpened);
}

bool bundleplay::registers(uint32_t sceneId) {
    const PlaySessionState& session = playSession();
    return !session.active || !session.hiddenScenes.count(sceneId);
}

void bundleplay::sceneLoading(Project& project, uint32_t sceneId) {
    const PlaySessionState& session = playSession();
    if (!session.active) return;
    const auto found = session.sceneBundle.find(sceneId);
    const SceneProject* scene = project.getScene(sceneId);
    // a scene of no bundle (not in the build): nothing it opens is any bundle's
    sessionSetAttribution(found == session.sceneBundle.end() ? std::string() : found->second, scene ? scene->name : std::string());
}

void bundleplay::end(Project& project) {
    PlaySessionState& session = playSession();
    if (!session.active) return;
    std::map<std::string, std::map<std::string, std::string>> opened;
    {
        PlayTraceRecorder& recorder = playTraceRecorder();
        std::lock_guard<std::mutex> lock(recorder.mutex);
        opened.swap(recorder.opened);
        recorder.active = false;
        recorder.bundle.clear();
        recorder.scene.clear();
        recorder.recorded = 0;
    }
    sessionClose(session);
    if (!opened.empty()) sessionReportTrace(project, opened);
}

bundleplay::GameScope::GameScope() : previous(jobs::setThreadMark(true)) {}

bundleplay::GameScope::~GameScope() {
    jobs::setThreadMark(previous);
}

}  // namespace jasperengine::editor
