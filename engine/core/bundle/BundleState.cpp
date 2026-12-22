// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleState.h"

#include "util/Base64.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>

namespace jasperengine::bundle {

using nlohmann::json;

namespace {

    const char* const kStatusNames[] = {"unseen", "probation", "healthy", "disabled"};

    bool bundleStateParseStatus(const std::string& text, Probation& out) {
        for (size_t i = 1; i < std::size(kStatusNames); i++) {
            if (text == kStatusNames[i]) {
                out = static_cast<Probation>(i);
                return true;
            }
        }
        return false;
    }

    json bundleStateIdJson(const BundleFileId& id) {
        return {{"name", id.name}, {"stamp", id.stamp}, {"size", id.size}};
    }

    BundleFileId bundleStateIdFrom(const json& in) {
        BundleFileId id;
        id.name = in.at("name").get<std::string>();
        id.stamp = in.at("stamp").get<int64_t>();
        id.size = in.at("size").get<uint64_t>();
        return id;
    }

}

const char* probationName(Probation probation) {
    return kStatusNames[static_cast<size_t>(probation)];
}

StateLoad BundleState::load(const std::filesystem::path& stateFile) {
    path = stateFile;
    extra = json::object();
    bundles.clear();
    pendingStart.clear();
    keys.clear();
    dirty = false;

    StateLoad result;
    std::error_code ec;
    if (!std::filesystem::exists(stateFile, ec)) return result;

    std::ifstream in(stateFile, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (!in.good() && !in.eof()) {
        result.kind = StateLoad::Kind::Corrupt;
        result.message = "the bundle state could not be read: startup protection starts afresh";
        return result;
    }
    json root = json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        result.kind = StateLoad::Kind::Corrupt;
        result.message = "the bundle state is not valid JSON: startup protection starts afresh";
        return result;
    }
    try {
        const int schema = root.value("schemaVersion", 0);
        if (schema < 1 || schema > SCHEMA_VERSION) {
            result.kind = StateLoad::Kind::Corrupt;
            result.message = "the bundle state is schema " + std::to_string(schema) + ", this player reads " +
                             std::to_string(SCHEMA_VERSION) + ": startup protection starts afresh";
            return result;
        }
        std::vector<BundleRecord> records;
        for (const json& item : root.value("bundles", json::array())) {
            BundleRecord record;
            record.id = bundleStateIdFrom(item);
            record.file = item.value("file", std::string());
            if (!bundleStateParseStatus(item.value("status", std::string()), record.status))
                throw std::runtime_error("bundle " + record.id.name + " has an unknown status");
            record.failedStarts = item.value("failedStarts", 0);
            for (const auto& [key, value] : item.items()) {
                if (key != "name" && key != "stamp" && key != "size" && key != "file" && key != "status" && key != "failedStarts")
                    record.extra[key] = value;
            }
            records.push_back(std::move(record));
        }
        std::vector<BundleFileId> pending;
        for (const json& item : root.value("start", json::array())) pending.push_back(bundleStateIdFrom(item));
        std::vector<std::pair<std::string, SealedKey>> sealedKeys;
        // (a named value: items() of a temporary dangles in a range-for before C++23)
        const json keyMap = root.value("keys", json::object());
        for (const auto& [name, item] : keyMap.items())
            sealedKeys.push_back({name, {item.at("stamp").get<int64_t>(), item.at("sealed").get<std::string>()}});

        for (const auto& [key, value] : root.items()) {
            if (key != "schemaVersion" && key != "bundles" && key != "start" && key != "keys") extra[key] = value;
        }
        bundles = std::move(records);
        pendingStart = std::move(pending);
        keys = std::move(sealedKeys);
    } catch (const std::exception& e) {
        extra = json::object();
        result.kind = StateLoad::Kind::Corrupt;
        result.message = std::string("the bundle state is damaged (") + e.what() + "): startup protection starts afresh";
        return result;
    }
    result.kind = StateLoad::Kind::Loaded;
    return result;
}

std::string BundleState::toJson() const {
    json root = extra;
    root["schemaVersion"] = SCHEMA_VERSION;
    json list = json::array();
    for (const BundleRecord& record : bundles) {
        json item = record.extra;
        item["name"] = record.id.name;
        item["stamp"] = record.id.stamp;
        item["size"] = record.id.size;
        item["file"] = record.file;
        item["status"] = probationName(record.status);
        item["failedStarts"] = record.failedStarts;
        list.push_back(std::move(item));
    }
    root["bundles"] = std::move(list);
    if (!pendingStart.empty()) {
        json start = json::array();
        for (const BundleFileId& id : pendingStart) start.push_back(bundleStateIdJson(id));
        root["start"] = std::move(start);
    }
    if (!keys.empty()) {
        json keyMap = json::object();
        for (const auto& [name, key] : keys) keyMap[name] = {{"stamp", key.stamp}, {"sealed", key.sealed}};
        root["keys"] = std::move(keyMap);
    }
    return root.dump(2);
}

io::WriteResult BundleState::persist() {
    // without a file (never loaded) the state lives in memory only
    if (!dirty || path.empty()) return {};
    io::WriteResult result = io::writeFileAtomic(path, toJson());
    // a failed write stays dirty: the next change tries again
    if (result.ok()) dirty = false;
    return result;
}

BundleRecord* BundleState::findRecord(const BundleFileId& id) {
    for (BundleRecord& record : bundles)
        if (record.id == id) return &record;
    return nullptr;
}

const BundleRecord* BundleState::find(const BundleFileId& id) const {
    for (const BundleRecord& record : bundles)
        if (record.id == id) return &record;
    return nullptr;
}

Probation BundleState::status(const BundleFileId& id) const {
    const BundleRecord* record = find(id);
    return record ? record->status : Probation::Unseen;
}

StartCheck BundleState::checkStart(const std::vector<BundleStateFile>& files) {
    StartCheck check;
    present = files;

    // still written down: that start neither became healthy nor ended cleanly (D20: it counts
    // against every bundle that was on probation in it)
    for (const BundleFileId& id : pendingStart) {
        BundleRecord* record = findRecord(id);
        if (!record || record->status != Probation::OnProbation) continue;
        record->failedStarts++;
        check.failedInPreviousStart.push_back(id);
        if (record->failedStarts >= kFailedStartsToDisable) {
            record->status = Probation::Disabled;
            check.disabledNow.push_back(id);
        }
    }
    if (!pendingStart.empty()) {
        pendingStart.clear();
        dirty = true;
    }

    const size_t before = bundles.size();
    bundles.erase(std::remove_if(bundles.begin(), bundles.end(), [&](const BundleRecord& record) {
        return std::none_of(files.begin(), files.end(), [&](const BundleStateFile& file) { return file.id == record.id; });
    }), bundles.end());
    if (bundles.size() != before) dirty = true;

    for (const BundleStateFile& file : files) {
        if (status(file.id) == Probation::Disabled) check.disabled.push_back(file);
        else check.usable.push_back(file);
    }
    return check;
}

StartBegin BundleState::beginStart(const std::vector<BundleStateFile>& active, bool waitForCleanup) {
    StartBegin begin;
    probation.clear();
    sceneLoadedAt.reset();
    for (const BundleStateFile& file : active) {
        BundleRecord* record = findRecord(file.id);
        if (!record) {
            BundleRecord added;
            added.id = file.id;
            added.file = file.file;
            bundles.push_back(std::move(added));
            record = &bundles.back();
            dirty = true;
        } else if (record->file != file.file) {
            record->file = file.file;
            dirty = true;
        }
        if (record->status == Probation::OnProbation) probation.push_back(file.id);
    }
    begin.onProbation = probation;
    if (!probation.empty()) {
        pendingStart = probation;
        dirty = true;
    }
    phase = !probation.empty() || waitForCleanup ? Phase::Window : Phase::Idle;
    begin.write = persist();
    return begin;
}

void BundleState::onStartSceneLoaded(double now) {
    if (phase == Phase::Window && !sceneLoadedAt) sceneLoadedAt = now;
}

HealthReport BundleState::becomeHealthy() {
    HealthReport report;
    report.completed = true;
    for (const BundleFileId& id : probation) {
        BundleRecord* record = findRecord(id);
        if (!record) continue;
        record->status = Probation::Healthy;
        record->failedStarts = 0;
        report.healthy.push_back(id);
    }
    // R31: the files this one replaced were kept only so the game could fall back to them
    for (const BundleFileId& id : report.healthy) {
        for (const BundleStateFile& file : present) {
            if (file.id.name == id.name && file.id.stamp < id.stamp &&
                std::none_of(report.deletableFiles.begin(), report.deletableFiles.end(),
                             [&](const BundleStateFile& old) { return old.file == file.file; }))
                report.deletableFiles.push_back(file);
        }
    }
    pendingStart.clear();
    if (!probation.empty()) dirty = true;
    phase = Phase::Healthy;
    report.write = persist();
    return report;
}

HealthReport BundleState::tick(double now) {
    if (phase != Phase::Window || !sceneLoadedAt || now - *sceneLoadedAt < kHealthyWindowSeconds) return {};
    return becomeHealthy();
}

HealthReport BundleState::markHealthy() {
    if (phase != Phase::Window && phase != Phase::Suspended) return {};
    return becomeHealthy();
}

FailureReport BundleState::onScriptError(double now) {
    FailureReport report;
    if (phase != Phase::Window) return report;
    // the window had already elapsed when this error came: the next tick makes the start healthy
    if (sceneLoadedAt && now - *sceneLoadedAt >= kHealthyWindowSeconds) return report;
    for (const BundleFileId& id : probation) {
        BundleRecord* record = findRecord(id);
        if (!record || record->status != Probation::OnProbation) continue;
        record->failedStarts++;
        report.counted.push_back(id);
        if (record->failedStarts >= kFailedStartsToDisable) {
            record->status = Probation::Disabled;
            report.disabled.push_back(id);
        }
    }
    // counted now: the start must not count again at the next start, however this session ends
    pendingStart.clear();
    if (!probation.empty()) dirty = true;
    phase = Phase::Failed;
    report.write = persist();
    return report;
}

StateChange BundleState::onCleanExit() {
    StateChange change;
    if (phase != Phase::Window && phase != Phase::Suspended) return change;
    pendingStart.clear();
    if (!probation.empty()) dirty = true;
    phase = Phase::Ended;
    change.changed = true;
    change.write = persist();
    return change;
}

StateChange BundleState::onSuspend() {
    StateChange change;
    if (phase != Phase::Window) return change;
    // a suspended game may be killed by the platform without running again: not a failure
    pendingStart.clear();
    if (!probation.empty()) dirty = true;
    phase = Phase::Suspended;
    change.changed = true;
    change.write = persist();
    return change;
}

StateChange BundleState::onResume() {
    StateChange change;
    if (phase != Phase::Suspended) return change;
    pendingStart = probation;
    if (!probation.empty()) dirty = true;
    phase = Phase::Window;
    change.changed = true;
    change.write = persist();
    return change;
}

StateChange BundleState::enable(const std::string& name) {
    StateChange change;
    for (BundleRecord& record : bundles) {
        if (record.id.name != name || record.status != Probation::Disabled) continue;
        record.status = Probation::OnProbation;
        record.failedStarts = 0;
        change.changed = true;
    }
    if (change.changed) {
        dirty = true;
        change.write = persist();
    }
    return change;
}

StateChange BundleState::rememberKey(const std::string& name, int64_t stamp, std::string_view key, const SealBytes& seal) {
    StateChange change;
    std::string sealed;
    if (!seal || !seal(key, sealed) || sealed.empty()) return change;
    SealedKey entry{stamp, Base64::encode(reinterpret_cast<const unsigned char*>(sealed.data()), sealed.size())};
    auto found = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.first == name; });
    if (found != keys.end()) found->second = std::move(entry);
    else keys.push_back({name, std::move(entry)});
    dirty = true;
    change.changed = true;
    change.write = persist();
    return change;
}

StateChange BundleState::forgetKey(const std::string& name) {
    StateChange change;
    auto found = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.first == name; });
    if (found == keys.end()) return change;
    keys.erase(found);
    dirty = true;
    change.changed = true;
    change.write = persist();
    return change;
}

std::optional<RememberedKey> BundleState::rememberedKey(const std::string& name, const UnsealBytes& unseal) const {
    auto found = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.first == name; });
    if (found == keys.end() || !unseal) return std::nullopt;
    const std::vector<unsigned char> sealed = Base64::decode(found->second.sealed);
    RememberedKey key;
    key.stamp = found->second.stamp;
    if (!unseal(std::string_view(reinterpret_cast<const char*>(sealed.data()), sealed.size()), key.key)) return std::nullopt;
    return key;
}

std::optional<int64_t> BundleState::rememberedKeyStamp(const std::string& name) const {
    auto found = std::find_if(keys.begin(), keys.end(), [&](const auto& item) { return item.first == name; });
    if (found == keys.end()) return std::nullopt;
    return found->second.stamp;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
