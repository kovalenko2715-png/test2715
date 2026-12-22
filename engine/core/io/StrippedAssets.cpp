// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "StrippedAssets.h"

#include "Log.h"
#include "System.h"

#include <atomic>
#include <mutex>
#include <set>

using namespace jasperengine;

namespace {

    struct StrippedAssetList {
        std::mutex mutex;
        std::map<std::string, std::string> paths;
        std::set<std::string> explained;
        std::atomic<bool> any{false};
    };

    StrippedAssetList& strippedAssetList() {
        static StrippedAssetList list;
        return list;
    }

    // Check Build Content in Play: the checker and the paths it has seen
    struct StrippedAssetCheck {
        std::mutex mutex;
        std::shared_ptr<StrippedAssets::Checker> checker;
        std::set<std::string> seen;
        std::atomic<bool> on{false};
    };

    StrippedAssetCheck& strippedAssetCheck() {
        static StrippedAssetCheck check;
        return check;
    }

    thread_local int strippedAssetsGameScopes = 0;

}

void StrippedAssets::set(std::map<std::string, std::string> paths) {
    StrippedAssetList& list = strippedAssetList();
    std::lock_guard<std::mutex> lock(list.mutex);
    list.paths = std::move(paths);
    list.explained.clear();
    list.any = !list.paths.empty();
}

bool StrippedAssets::empty() {
    return !strippedAssetList().any;
}

std::string StrippedAssets::message(const std::string& path, const std::string& reason) {
    if (reason.rfind("excluded: ", 0) == 0)
        return path + " was left out of the build (Exclude From Build: " + reason.substr(10) + "): take it off that list";
    return path + " was stripped from the build (Asset Stripping: Referenced Only): add it to Always Include";
}

std::string StrippedAssets::assetKey(const std::string& path) {
    // the forms a load names a file by: "asset://x", the asset root's absolute path, "./x"
    std::string key = path;
    for (char& c : key) {
        if (c == '\\') c = '/';
    }
    if (key.rfind("asset://", 0) == 0) key = key.substr(8);
    else if (key.find("://") != std::string::npos) return std::string();
    std::string root = System::instance().getAssetPath();
    for (char& c : root) {
        if (c == '\\') c = '/';
    }
    if (!root.empty() && key.size() > root.size() + 1 && key.compare(0, root.size(), root) == 0 && key[root.size()] == '/')
        key = key.substr(root.size() + 1);
    while (key.rfind("./", 0) == 0) key = key.substr(2);
    // an absolute path outside the asset root, or one climbing out of it, is no asset
    if (key.empty() || key[0] == '/' || (key.size() > 1 && key[1] == ':') || key.rfind("../", 0) == 0) return std::string();
    return key;
}

bool StrippedAssets::explainMissing(const std::string& path) {
    StrippedAssetList& list = strippedAssetList();
    if (!list.any) return false;
    const std::string key = assetKey(path);
    if (key.empty()) return false;
    std::string reason;
    {
        std::lock_guard<std::mutex> lock(list.mutex);
        const auto found = list.paths.find(key);
        if (found == list.paths.end()) return false;
        if (!list.explained.insert(key).second) return true;
        reason = found->second;
    }
    Log::warn("%s", message(key, reason).c_str());
    return true;
}

void StrippedAssets::setCheck(std::shared_ptr<Checker> checker) {
    StrippedAssetCheck& check = strippedAssetCheck();
    std::lock_guard<std::mutex> lock(check.mutex);
    check.checker = std::move(checker);
    check.seen.clear();
    check.on.store(check.checker != nullptr, std::memory_order_release);
}

bool StrippedAssets::checking() {
    return strippedAssetCheck().on.load(std::memory_order_acquire);
}

void StrippedAssets::noteLoad(const std::string& path) {
    StrippedAssetCheck& check = strippedAssetCheck();
    if (!check.on.load(std::memory_order_relaxed) || strippedAssetsGameScopes == 0) return;
    const std::string key = assetKey(path);
    if (key.empty()) return;
    std::shared_ptr<Checker> checker;
    {
        std::lock_guard<std::mutex> lock(check.mutex);
        if (!check.checker || !check.seen.insert(key).second) return;
        checker = check.checker;
    }
    const std::string reason = checker->reason(key);
    if (!reason.empty()) checker->leftOut(key, reason);
}

StrippedAssets::GameScope::GameScope() {
    strippedAssetsGameScopes++;
}

StrippedAssets::GameScope::~GameScope() {
    strippedAssetsGameScopes--;
}

bool StrippedAssets::inGameScope() {
    return strippedAssetsGameScopes > 0;
}
