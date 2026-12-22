// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "Bundles.h"

#include "BundleCatalogFile.h"
#include "BundleContentCipher.h"
#include "BundlePlayHost.h"
#include "BundleSession.h"
#include "Log.h"
#include "io/watch/FileWatcher.h"
#include "jobs/JobSystem.h"
#include "script/LuaBinding.h"
#include "thread/MainThreadQueue.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <iterator>
#include <system_error>

using namespace jasperengine;

namespace {

    BundleError bundlesNoBundles() {
        return {"not_available", "this game has no bundles: build it with a bundle signing key (Build Settings > Bundles)"};
    }

    BundleInfo bundlesInfoOf(const bundle::BundleSession& session, int candidate, const std::vector<LuaBinding::LuaCopy>& loaded) {
        const bundle::BundleTable& table = *session.table;
        const bundle::BundleCandidate& entry = table.candidates()[size_t(candidate)];
        const bundle::BundleManifest& manifest = *entry.manifest;
        const bundle::CandidateStatus& status = table.statuses()[size_t(candidate)];
        BundleInfo info;
        info.name = manifest.name;
        info.stamp = static_cast<int64_t>(manifest.buildStamp);
        info.version = manifest.version;
        info.source = entry.source == bundle::BundleSource::Embedded ? "embedded" : "file";
        if (entry.source == bundle::BundleSource::File) info.path = bundle::sessionDataPath(session.files[size_t(entry.handle)].check.fileName);
        info.status = bundle::statusName(status.status);
        info.reason = status.reason;
        info.data = manifest.data;
        for (const bundle::BundleScene& scene : manifest.scenes) info.scenes.push_back(scene.name);
        for (const bundle::PrivateModule& module : status.privateModules) info.privateModules.push_back(module.key);
        // and what the loader runs of it in its own view where another copy is the newest (an
        // attached script, a module this session loaded)
        for (const LuaBinding::LuaCopy& copy : loaded) {
            if (copy.chunkView != candidate) continue;
            const std::string key = "lua/" + copy.path;
            const bundle::ServedFile newest = table.find(key);
            if (!newest || newest.bundle == candidate) continue;
            if (std::find(info.privateModules.begin(), info.privateModules.end(), key) == info.privateModules.end()) info.privateModules.push_back(key);
        }
        std::sort(info.privateModules.begin(), info.privateModules.end());
        std::string corrupt;
        if (session.corruption->find(candidate, corrupt)) {
            info.status = bundle::kCorrupt;
            info.reason = corrupt;
        }
        return info;
    }

    // R25 for one manifest: whether this player could mount it, and why not
    bundle::CandidateStatus bundlesCompatibility(const bundle::PlayerCapabilities& capabilities, std::shared_ptr<const bundle::BundleManifest> manifest) {
        std::vector<bundle::BundleCandidate> one(1);
        one[0].manifest = std::move(manifest);
        const bundle::BundleTable table = bundle::BundleTable::build(std::move(one), capabilities);
        return table.statuses()[0];
    }

    // what every mount checks before it reads anything: the file, the apply mode (R19: the call's,
    // else the project's Apply Updates as the settings that won at start have it), the key
    bool bundlesPrepareMount(bundle::BundleSession& session, const std::string& path, const BundleMountOptions& options, std::filesystem::path& file,
                             bundle::BundleVerifyOptions& verify, bool& whenMounted, BundleMountResult& result) {
        whenMounted = options.apply == "when_mounted" ||
                      (options.apply.empty() && session.options.applyUpdates == player::PlayerConfig::ApplyUpdates::WhenMounted);
        if (!options.apply.empty() && options.apply != "next_start" && options.apply != "when_mounted") {
            result.error = {"not_available", "apply is \"next_start\" or \"when_mounted\", not \"" + options.apply + "\""};
            return false;
        }
        if (!bundle::sessionBundlePath(session, path, file)) {
            result.error = {"not_in_bundle_directory", "'" + path + "' is not a .jbundle file of " + Bundles::DIRECTORY +
                                                           ": download it there (Http.download to " + Bundles::DIRECTORY + "<name>.jbundle)"};
            return false;
        }
        verify = bundle::sessionVerifyOptions(session);
        if (!options.key.empty()) {
            bundle::CipherKey key{};
            if (!bundle::parseOwnKey(options.key, key)) {
                result.error = {bundle::kBadKey, "a bundle's own key is 64 hex digits, as the export wrote it beside the bundle"};
                return false;
            }
            verify.ownKey = key;
            bundle::wipe(key);
        }
        if (options.remember && !options.key.empty() && !bundle::sessionHasProjectKey()) {
            std::string error;
            std::string sealed;
            bundle::sessionContentKeys().seal("", sealed, error);
            result.error = {"not_available", error};
            return false;
        }
        return true;
    }

    // R54 remember: the key kept sealed, after the mount it opened
    void bundlesRemember(bundle::BundleSession& session, BundleMountResult& result, const std::string& key) {
        if (result.error || !session.stateInUse) return;
        std::string why;
        const bundle::StateChange kept = session.state.rememberKey(result.name, result.stamp, key, [&why](std::string_view plain, std::string& sealed) {
            return bundle::sessionContentKeys().seal(plain, sealed, why);
        });
        if (!kept.changed) {
            result.error = {"not_available", "bundle '" + result.name + "' is mounted, but its key is not kept: " + why};
            return;
        }
        bundle::sessionSyncData();
    }

    BundleMountResult bundlesFinishMount(uint64_t sessionId, bundle::BundleFileCheck check, const BundleMountOptions& options) {
        BundleMountResult result;
        bundle::BundleSession* session = bundle::bundleSession();
        if (!session || session->id != sessionId) {
            result.error = {"not_available", "the game's bundles ended before the mount finished: mount it again"};
            return result;
        }
        const bool keyGiven = !options.key.empty();
        result = bundle::sessionMount(*session, std::move(check));
        if (keyGiven && options.remember) bundlesRemember(*session, result, options.key);
        return result;
    }

    // R19 When Mounted: applied when nothing loads (`busy` empty); else the file is mounted At Next
    // Start and the caller learns what kept the update from applying
    BundleMountResult bundlesFinishWhenMounted(bundle::BundleSession& session, bundle::BundleFileCheck check, const BundleMountOptions& options,
                                               const std::string& busy, double waited) {
        if (busy.empty()) {
            BundleMountResult result = bundle::sessionMountWhenMounted(session, std::move(check));
            if (!options.key.empty() && options.remember) bundlesRemember(session, result, options.key);
            return result;
        }
        BundleMountResult result = bundle::sessionMount(session, std::move(check));
        if (!options.key.empty() && options.remember) bundlesRemember(session, result, options.key);
        if (result.error) return result;
        char seconds[32];
        std::snprintf(seconds, sizeof(seconds), "%.1f", waited);
        const std::string message = "Apply Updates: When Mounted applies an update only when nothing loads, and " + busy + " was in flight" +
                                    (waited > 0.0 ? std::string(" for ") + seconds + " s" : std::string()) + ": bundle '" + result.name +
                                    "' is mounted At Next Start (status " + result.status +
                                    "); mount it again when nothing loads to apply it now, or restart the game";
        Log::warn("Bundles: %s", message.c_str());
        result.error = {"restart_required", message};
        return result;
    }

    // R19 When Mounted, from Bundles::mount: at the start of a frame (jobs::postToMain), once
    // nothing loads, at most BundleStartOptions::applyWaitSeconds after the file was verified
    void bundlesApplyWhenSafe(uint64_t sessionId, std::shared_ptr<bundle::BundleFileCheck> check, BundleMountOptions options,
                              Bundles::MountCallback callback, std::chrono::steady_clock::time_point since) {
        BundleMountResult result;
        bundle::BundleSession* session = bundle::bundleSession();
        if (!session || session->id != sessionId) {
            result.error = {"not_available", "the game's bundles ended before the mount finished: mount it again"};
        } else {
            const std::string busy = bundle::BundleRuntime::loadInFlight();
            const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - since).count();
            if (!busy.empty() && waited < session->options.applyWaitSeconds) {
                jobs::postToMain([sessionId, check, options, callback, since]() { bundlesApplyWhenSafe(sessionId, check, options, callback, since); });
                return;
            }
            result = bundlesFinishWhenMounted(*session, std::move(*check), options, busy, waited);
        }
        // called back where every other mount's callback runs
        MainThreadQueue::post([callback, result]() {
            if (callback) callback(result);
        });
    }

    bool bundlesReadFile(const std::filesystem::path& path, std::vector<uint8_t>& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return !in.bad();
    }

    // what a file of data://bundles/ is for Bundles.compare: in use, waiting, or refused and why
    bundle::InstalledFile bundlesInstalledFile(const bundle::BundleSession& session, const bundle::SessionFile& file) {
        bundle::InstalledFile out;
        out.stamp = static_cast<int64_t>(file.check.envelope.buildStamp);
        auto unusable = [&out](const std::string& status, const std::string& reason) {
            out.state = bundle::InstalledFileState::Unusable;
            out.status = status;
            out.reason = reason;
        };
        if (file.candidate < 0) {
            // never a candidate: waiting for its key, or refused before the table saw it
            if (file.check.status == bundle::kLocked || file.check.status == bundle::kBadKey) out.state = bundle::InstalledFileState::Locked;
            else unusable(file.check.ok() ? std::string(bundle::kCorrupt) : file.check.status, file.check.reason);
            return out;
        }
        std::string corrupt;
        if (session.corruption->find(file.candidate, corrupt)) {
            unusable(bundle::kCorrupt, corrupt);
            return out;
        }
        const bundle::CandidateStatus& status = session.table->statuses()[size_t(file.candidate)];
        switch (status.status) {
            case bundle::BundleStatus::Active: out.state = bundle::InstalledFileState::Active; break;
            case bundle::BundleStatus::PendingRestart: out.state = bundle::InstalledFileState::PendingRestart; break;
            case bundle::BundleStatus::Disabled: out.state = bundle::InstalledFileState::Disabled; break;
            case bundle::BundleStatus::Locked: out.state = bundle::InstalledFileState::Locked; break;
            case bundle::BundleStatus::Superseded: out.state = bundle::InstalledFileState::Other; break;
            default: unusable(bundle::statusName(status.status), status.reason); break;
        }
        return out;
    }

}

bool Bundles::enabled() {
    return bundle::bundleSession() != nullptr || bundle::bundlePlayHost() != nullptr;
}

std::vector<BundleInfo> Bundles::list() {
    std::vector<BundleInfo> out;
    const bundle::BundleSession* session = bundle::bundleSession();
    // the editor's Play (R40)
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->list() : out;
    const bundle::BundleTable& table = *session->table;
    const std::vector<LuaBinding::LuaCopy> loaded = LuaBinding::getLuaCopies();
    for (size_t i = 0; i < table.candidates().size(); i++) {
        const bundle::BundleCandidate& candidate = table.candidates()[i];
        if (candidate.source == bundle::BundleSource::File && session->files[size_t(candidate.handle)].removed) continue;
        out.push_back(bundlesInfoOf(*session, int(i), loaded));
    }
    // files the table never saw: unverified, locked, unreadable
    for (const bundle::SessionFile& file : session->files) {
        if (file.candidate >= 0 || file.removed) continue;
        BundleInfo info;
        info.name = file.check.name();
        info.stamp = static_cast<int64_t>(file.check.stamp());
        info.source = "file";
        info.path = bundle::sessionDataPath(file.check.fileName);
        info.status = file.check.ok() ? std::string(bundle::kCorrupt) : file.check.status;
        info.reason = file.check.reason;
        if (file.check.manifest) {
            info.version = file.check.manifest->version;
            info.data = file.check.manifest->data;
            for (const bundle::BundleScene& scene : file.check.manifest->scenes) info.scenes.push_back(scene.name);
        }
        out.push_back(std::move(info));
    }
    std::stable_sort(out.begin(), out.end(), [](const BundleInfo& a, const BundleInfo& b) {
        return a.name != b.name ? a.name < b.name : a.stamp > b.stamp;
    });
    return out;
}

std::optional<BundleInfo> Bundles::get(const std::string& name) {
    std::optional<BundleInfo> found;
    for (BundleInfo& info : list()) {
        if (info.name != name) continue;
        if (info.status == "active") return info;
        if (!found) found = std::move(info);
    }
    return found;
}

BundleError Bundles::info(const std::string& path, BundleFileInfo& out) {
    out = BundleFileInfo();
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->info(path, out) : bundlesNoBundles();
    std::filesystem::path file;
    if (!bundle::sessionDataFile(*session, path, file))
        return {"not_in_bundle_directory", "Bundles.info reads a file of data:// ('" + path + "' is not one): download it to " + DIRECTORY};
    const bundle::BundleFileCheck check = bundle::checkBundleFile(file, bundle::sessionVerifyOptions(*session));
    if (!check.envelopeRead) return {check.status, check.reason};
    out.name = check.envelope.name;
    out.stamp = static_cast<int64_t>(check.envelope.buildStamp);
    out.platform = check.envelope.platform;
    out.shaderLanguage = check.envelope.shaderLanguage;
    out.downloadSize = check.size;
    if (check.status == bundle::kLocked) {
        // R52: a locked file tells its envelope only
        out.locked = true;
        out.reason = check.reason;
        return {};
    }
    if (!check.ok()) return {check.status, check.reason};
    const bundle::BundleManifest& manifest = *check.manifest;
    out.version = manifest.version;
    out.data = manifest.data;
    for (const bundle::BundleScene& scene : manifest.scenes) out.scenes.push_back(scene.name);
    for (const auto& [key, entry] : manifest.files) out.unpackedSize += entry.size;
    const bundle::CandidateStatus status = bundlesCompatibility(bundle::sessionCapabilities(*session), check.manifest);
    out.compatible = status.status == bundle::BundleStatus::Active;
    out.reason = out.compatible ? std::string() : status.reason;
    return {};
}

BundleError Bundles::compare(const std::vector<uint8_t>& catalog, std::vector<BundleCompareRow>& rows) {
    rows.clear();
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->compare(catalog, rows) : bundlesNoBundles();
    bundle::CatalogReadOptions options;
    options.publicKeys = session->embedded.publicKeys;
    options.allowUnsigned = session->options.allowUnsigned;
    const std::shared_ptr<const bundle::PackCipher> cipher = bundle::sessionContentKeys().catalogCipher();
    options.cipher = cipher.get();
    const bundle::CatalogReadResult read = bundle::readCatalogFile(catalog, options);
    if (!read.ok()) {
        std::string code = bundle::kCorrupt;
        if (read.status == bundle::CatalogFileStatus::BadSignature) code = bundle::kBadSignature;
        else if (read.status == bundle::CatalogFileStatus::Locked) code = bundle::kLocked;
        else if (read.status == bundle::CatalogFileStatus::NeedsAppUpdate) code = bundle::kNeedsAppUpdate;
        return {code, read.error};
    }

    // what the device has of each name: the build in use, and its files
    std::map<std::string, bundle::InstalledBundle> installed;
    const bundle::BundleTable& table = *session->table;
    for (size_t i = 0; i < table.candidates().size(); i++) {
        if (table.statuses()[i].status != bundle::BundleStatus::Active) continue;
        const bundle::BundleCandidate& candidate = table.candidates()[i];
        bundle::InstalledBundle& entry = installed[candidate.manifest->name];
        entry.name = candidate.manifest->name;
        entry.stampInUse = static_cast<int64_t>(candidate.manifest->buildStamp);
        entry.embedded = candidate.source == bundle::BundleSource::Embedded;
    }
    for (const bundle::SessionFile& file : session->files) {
        if (!file.check.envelopeRead || file.removed) continue;
        bundle::InstalledBundle& entry = installed[file.check.envelope.name];
        entry.name = file.check.envelope.name;
        entry.files.push_back(bundlesInstalledFile(*session, file));
    }
    // the status of the device's build of each name: the one in use, else the newest (list()'s order)
    for (const BundleInfo& info : list()) {
        const auto it = installed.find(info.name);
        if (it != installed.end() && (it->second.status.empty() || info.status == "active")) it->second.status = info.status;
    }
    std::vector<bundle::InstalledBundle> device;
    for (auto& [name, entry] : installed) device.push_back(std::move(entry));

    const bundle::PlayerCapabilities& capabilities = bundle::sessionCapabilities(*session);
    const std::string catalogPlatform = read.catalog.platform;
    const std::string catalogShaders = read.catalog.shaderLanguage;
    const bundle::CompatibilityCheck check = [&capabilities, catalogPlatform, catalogShaders](const bundle::CatalogEntry& entry) {
        auto manifest = std::make_shared<bundle::BundleManifest>();
        manifest->name = entry.name;
        manifest->buildStamp = static_cast<uint64_t>(entry.stamp);
        manifest->platform = catalogPlatform;
        manifest->shaderLanguage = catalogShaders;
        unsigned major = 0, minor = 0;
        if (std::sscanf(entry.contentFormat.c_str(), "%u.%u", &major, &minor) == 2) {
            manifest->contentMajor = static_cast<uint16_t>(major);
            manifest->contentMinor = static_cast<uint16_t>(minor);
        }
        manifest->modules = entry.modules;
        manifest->scriptClasses = entry.cppClasses;
        manifest->textureFamilies = entry.textureFamilies;
        const bundle::CandidateStatus status = bundlesCompatibility(capabilities, std::move(manifest));
        bundle::Compatibility out;
        if (status.status == bundle::BundleStatus::WrongPlatform) out.code = bundle::Compatibility::Code::WrongPlatform;
        else if (status.status != bundle::BundleStatus::Active) out.code = bundle::Compatibility::Code::NeedsAppUpdate;
        out.reason = status.reason;
        return out;
    };
    bundle::CompareTarget target;
    target.platform = session->capabilities.platform;
    target.backend = session->backend;
    std::vector<bundle::CompareRow> compared;
    std::string error;
    if (!bundle::compare(read.catalog, target, device, check, compared, error)) return {"wrong_platform", error};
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
        out.path = std::string(DIRECTORY) + row.downloadFile;
        rows.push_back(std::move(out));
    }
    return {};
}

BundleError Bundles::compareFile(const std::string& path, std::vector<BundleCompareRow>& rows) {
    rows.clear();
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->compareFile(path, rows) : bundlesNoBundles();
    std::filesystem::path file;
    std::vector<uint8_t> bytes;
    if (!bundle::sessionDataFile(*session, path, file)) return {"not_in_bundle_directory", "Bundles.compare reads a catalog of data:// ('" + path + "' is not one)"};
    if (!bundlesReadFile(file, bytes)) return {bundle::kCorrupt, "the catalog " + path + " cannot be read: download it again"};
    return compare(bytes, rows);
}

void Bundles::mount(const std::string& path, const BundleMountOptions& options, MountCallback callback) {
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session && bundle::bundlePlayHost()) {
        bundle::bundlePlayHost()->mount(path, options, std::move(callback));
        return;
    }
    BundleMountResult refused;
    std::filesystem::path file;
    bundle::BundleVerifyOptions verify;
    bool whenMounted = false;
    if (!session) refused.error = bundlesNoBundles();
    if (!session || !bundlesPrepareMount(*session, path, options, file, verify, whenMounted, refused)) {
        // an error is called back as a result is: on the main thread, after this call
        MainThreadQueue::post([callback, refused]() {
            if (callback) callback(refused);
        });
        return;
    }
    // R36: verified off the main thread, mounted on it
    const uint64_t sessionId = session->id;
    jobs::enqueueDetached([file, verify, sessionId, options, callback, whenMounted]() {
        auto check = std::make_shared<bundle::BundleFileCheck>(bundle::checkBundleFile(file, verify));
        if (whenMounted) {
            const auto since = std::chrono::steady_clock::now();
            jobs::postToMain([check, sessionId, options, callback, since]() { bundlesApplyWhenSafe(sessionId, check, options, callback, since); });
            return;
        }
        MainThreadQueue::post([check, sessionId, options, callback]() {
            const BundleMountResult result = bundlesFinishMount(sessionId, std::move(*check), options);
            if (callback) callback(result);
        });
    }, jobs::Lane::Background, "bundle-mount");
}

BundleMountResult Bundles::mountNow(const std::string& path, const BundleMountOptions& options) {
    BundleMountResult result;
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session && bundle::bundlePlayHost()) return bundle::bundlePlayHost()->mountNow(path, options);
    if (!session) {
        result.error = bundlesNoBundles();
        return result;
    }
    std::filesystem::path file;
    bundle::BundleVerifyOptions verify;
    bool whenMounted = false;
    if (!bundlesPrepareMount(*session, path, options, file, verify, whenMounted, result)) return result;
    if (whenMounted) return bundlesFinishWhenMounted(*session, bundle::checkBundleFile(file, verify), options, bundle::BundleRuntime::loadInFlight(), 0.0);
    return bundlesFinishMount(session->id, bundle::checkBundleFile(file, verify), options);
}

namespace {

    BundleMountResult bundlesUnlockNow(const std::string& name, const std::string& key, const BundleUnlockOptions& options,
                                       const Bundles::MountCallback& callback) {
        const bool remember = options.remember;
        BundleMountResult result;
        result.name = name;
        bundle::BundleSession* session = bundle::bundleSession();
        if (!session) {
            result.error = bundlesNoBundles();
            return result;
        }
        if (!options.apply.empty() && options.apply != "next_start" && options.apply != "when_mounted") {
            result.error = {"not_available", "apply is \"next_start\" or \"when_mounted\", not \"" + options.apply + "\""};
            return result;
        }
        const bool whenMounted = options.apply == "when_mounted" ||
                                 (options.apply.empty() && session->options.applyUpdates == player::PlayerConfig::ApplyUpdates::WhenMounted);
        bundle::CipherKey cipherKey{};
        if (!bundle::parseOwnKey(key, cipherKey)) {
            result.error = {bundle::kBadKey, "a bundle's own key is 64 hex digits, as the export wrote it beside the bundle"};
            return result;
        }
        if (remember && !bundle::sessionHasProjectKey()) {
            bundle::wipe(cipherKey);
            std::string error;
            std::string sealed;
            bundle::sessionContentKeys().seal("", sealed, error);
            result.error = {"not_available", error};
            return result;
        }
        // the newest file of that name waiting for its key
        bundle::SessionFile* waiting = nullptr;
        for (bundle::SessionFile& file : session->files) {
            if (file.removed || !file.check.ownKey || file.check.name() != name || file.check.ok()) continue;
            if (file.check.status != bundle::kLocked && file.check.status != bundle::kBadKey) continue;
            if (!waiting || file.check.stamp() > waiting->check.stamp()) waiting = &file;
        }
        if (!waiting) {
            bundle::wipe(cipherKey);
            if (const std::optional<BundleInfo> known = Bundles::get(name); known && known->status == "active") {
                result.status = known->status;
                result.stamp = known->stamp;
                return result;
            }
            result.error = {"not_in_bundle_directory", "no locked file of bundle '" + name + "' is in " + Bundles::DIRECTORY +
                                                           ": download it there, then Bundles.mount(path, {key = ...})"};
            return result;
        }
        bundle::BundleFileCheck check = waiting->check;
        const bool opened = bundle::unlockBundleFile(check, cipherKey);
        bundle::wipe(cipherKey);
        if (!opened) {
            // R54: a wrong key gives bad_key, and the file stays locked for the right one
            result.error = {check.status, check.reason};
            result.status = check.status;
            result.stamp = static_cast<int64_t>(check.stamp());
            waiting->check.status = bundle::kBadKey;
            waiting->check.reason = check.reason;
            return result;
        }
        // R54: its own new paths are readable at once (At Next Start); under When Mounted the rest
        // (the copies it replaces, Lua reloads, settings) is applied at the next safe point, as a
        // mount's is: the call may come in the middle of a frame
        auto scheduled = std::make_shared<bundle::BundleFileCheck>(check);
        result = bundle::sessionMount(*session, std::move(check));
        if (remember) bundlesRemember(*session, result, key);
        if (whenMounted && !result.error) {
            result.applies = "next_frame";
            BundleMountOptions apply;
            apply.apply = "when_mounted";
            const uint64_t sessionId = session->id;
            const auto since = std::chrono::steady_clock::now();
            jobs::postToMain([sessionId, scheduled, apply, callback, since]() { bundlesApplyWhenSafe(sessionId, scheduled, apply, callback, since); });
        }
        return result;
    }

}

BundleMountResult Bundles::unlock(const std::string& name, const std::string& key, bool remember) {
    BundleUnlockOptions options;
    options.remember = remember;
    return unlock(name, key, options, nullptr);
}

BundleMountResult Bundles::unlock(const std::string& name, const std::string& key, const BundleUnlockOptions& options, MountCallback callback) {
    // the editor's Play (R40)
    if (!bundle::bundleSession() && bundle::bundlePlayHost()) return bundle::bundlePlayHost()->unlock(name, key, options, std::move(callback));
    BundleMountResult result = bundlesUnlockNow(name, key, options, callback);
    // a callback is called once: with the When Mounted result when one is scheduled, else now's
    if (callback && result.applies.empty()) {
        MainThreadQueue::post([callback, result]() { callback(result); });
    }
    return result;
}

BundleError Bundles::forget(const std::string& name) {
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->forget(name) : bundlesNoBundles();
    if (session->stateInUse && session->state.forgetKey(name).changed) bundle::sessionSyncData();
    return {};
}

BundleError Bundles::availability() {
    return {};
}

BundleError Bundles::remove(const std::string& name) {
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->remove(name) : bundlesNoBundles();
    bool any = false;
    for (bundle::SessionFile& file : session->files) {
        if (file.removed || file.check.name() != name) continue;
        any = true;
        // R31: a mounted bundle stays until the game ends; the file is the build that is here now,
        // not one downloaded to the same path later
        const bool mounted = file.candidate >= 0 && session->table->statuses()[size_t(file.candidate)].status == bundle::BundleStatus::Active;
        bundle::sessionRemoveFile(*session, file, mounted);
    }
    if (!any) return {"not_in_bundle_directory", "no file of bundle '" + name + "' is in " + DIRECTORY};
    bundle::sessionSyncData();
    return {};
}

BundleError Bundles::enable(const std::string& name) {
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session) return bundle::bundlePlayHost() ? bundle::bundlePlayHost()->enable(name) : bundlesNoBundles();
    if (session->stateInUse && session->state.enable(name).changed) bundle::sessionSyncData();
    return {};
}

bool Bundles::markHealthy() {
    bundle::BundleSession* session = bundle::bundleSession();
    if (!session && bundle::bundlePlayHost()) return bundle::bundlePlayHost()->markHealthy();
    if (!session || !session->stateInUse) return false;
    const bundle::HealthReport report = session->state.markHealthy();
    bundle::sessionHealthy(*session, report);
    return !report.healthy.empty();
}

#endif  // JASPERENGINE_BUNDLES_ENABLED
