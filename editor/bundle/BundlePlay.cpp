// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundlePlay.h"

#include "util/SafeWrite.h"

#include "json.hpp"
#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>

namespace jasperengine::editor {

namespace {

    namespace fs = std::filesystem;

    std::string playReadText(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return std::string();
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // .jasperengine is the editor's own: a write there is not a project file
    io::WriteResult playWriteInternal(const fs::path& file, const std::string& text) {
        io::AtomicWriteOptions options;
        options.durability = io::Durability::Cache;
        safewrite::EditorInternal own(file);
        return io::writeFileAtomic(file, text, options);
    }

    std::atomic<uint64_t> playRevision{1};

    std::string playFolderOf(const std::string& path) {
        const size_t slash = path.rfind('/');
        return slash == std::string::npos ? std::string() : path.substr(0, slash);
    }

}

// ---------------------------------------------------------------- PlayBundleState

PlayBundleState::PlayBundleState(std::vector<PlayBundle> bundles, const std::set<std::string>& notInstalled, int64_t stamp, std::string projectVersion)
    : version(std::move(projectVersion)) {
    for (PlayBundle& bundle : bundles) {
        Entry entry;
        entry.installed = notInstalled.count(bundle.name) == 0;
        entry.stamp = stamp;
        entry.bundle = std::move(bundle);
        entries.push_back(std::move(entry));
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.bundle.name < b.bundle.name; });
}

const PlayBundle* PlayBundleState::find(const std::string& name) const {
    for (const Entry& entry : entries)
        if (entry.bundle.name == name) return &entry.bundle;
    return nullptr;
}

bool PlayBundleState::installed(const std::string& name) const {
    for (const Entry& entry : entries)
        if (entry.bundle.name == name) return entry.installed;
    return false;
}

std::set<std::string> PlayBundleState::notInstalled() const {
    std::set<std::string> out;
    for (const Entry& entry : entries)
        if (!entry.installed) out.insert(entry.bundle.name);
    return out;
}

std::vector<BundleInfo> PlayBundleState::list() const {
    std::vector<BundleInfo> out;
    for (const Entry& entry : entries) {
        if (!entry.installed) continue;
        BundleInfo info;
        info.name = entry.bundle.name;
        info.stamp = entry.stamp;
        info.version = version;
        info.source = entry.mounted ? "file" : "embedded";
        info.path = entry.path;
        info.status = "active";
        info.data = entry.bundle.data;
        info.scenes = entry.bundle.scenes;
        out.push_back(std::move(info));
    }
    return out;
}

BundleMountResult PlayBundleState::mount(const std::string& name, int64_t stamp, const std::string& dataPath) {
    BundleMountResult result;
    result.name = name;
    result.stamp = stamp;
    auto it = std::find_if(entries.begin(), entries.end(), [&name](const Entry& entry) { return entry.bundle.name == name; });
    if (it == entries.end()) {
        result.error = {"not_available", "the project has no bundle '" + name + "': Play mounts only the bundles the project defines, whose "
                                         "content it plays (Build Settings > Bundles)"};
        return result;
    }
    result.status = "active";
    if (it->installed) {
        // the project's content already, or a file mounted earlier in this Play
        result.stamp = it->stamp;
        return result;
    }
    it->installed = true;
    it->mounted = true;
    it->stamp = stamp;
    it->path = dataPath;
    result.activated.push_back(name);
    result.scenes = it->bundle.scenes;
    return result;
}

std::vector<bundle::InstalledBundle> PlayBundleState::device() const {
    std::vector<bundle::InstalledBundle> out;
    for (const Entry& entry : entries) {
        bundle::InstalledBundle held;
        held.name = entry.bundle.name;
        if (entry.installed) {
            held.stampInUse = entry.stamp;
            held.status = "active";
            held.embedded = !entry.mounted;
            if (entry.mounted) held.files.push_back({entry.stamp, bundle::InstalledFileState::Active});
        }
        out.push_back(std::move(held));
    }
    return out;
}

// ---------------------------------------------------------------- toggles, files

fs::path bundleplay::togglesFile(const fs::path& projectPath) {
    return projectPath / ".jasperengine" / "user" / "bundles.yaml";
}

std::string bundleplay::encodeToggles(const std::set<std::string>& names) {
    YAML::Emitter out;
    out << YAML::BeginMap << YAML::Key << "simulateNotInstalled" << YAML::Value << YAML::BeginSeq;
    for (const std::string& name : names) out << name;
    out << YAML::EndSeq << YAML::EndMap;
    return std::string(out.c_str()) + "\n";
}

std::set<std::string> bundleplay::parseToggles(const std::string& text) {
    std::set<std::string> out;
    try {
        const YAML::Node root = YAML::Load(text);
        const YAML::Node list = root.IsMap() ? root["simulateNotInstalled"] : YAML::Node();
        if (!list || !list.IsSequence()) return out;
        for (const YAML::Node& item : list)
            if (item.IsScalar() && !item.Scalar().empty()) out.insert(item.Scalar());
    } catch (const YAML::Exception&) {
        out.clear();
    }
    return out;
}

std::set<std::string> bundleplay::simulatedNotInstalled(const fs::path& projectPath) {
    return parseToggles(playReadText(togglesFile(projectPath)));
}

io::WriteResult bundleplay::setSimulatedNotInstalled(const fs::path& projectPath, const std::string& name, bool on) {
    std::set<std::string> names = simulatedNotInstalled(projectPath);
    if (on) names.insert(name);
    else names.erase(name);
    playRevision.fetch_add(1, std::memory_order_relaxed);
    return playWriteInternal(togglesFile(projectPath), encodeToggles(names));
}

uint64_t bundleplay::revision() {
    return playRevision.load(std::memory_order_relaxed);
}

std::map<std::string, std::string> bundleplay::notInstalledFiles(const std::map<std::string, std::vector<std::string>>& holdings,
                                                                 const std::set<std::string>& notInstalled) {
    std::map<std::string, std::string> out;
    if (notInstalled.empty()) return out;
    std::set<std::string> installedFiles;
    for (const auto& [bundle, files] : holdings)
        if (!notInstalled.count(bundle)) installedFiles.insert(files.begin(), files.end());
    // the map's order is the names': the first not installed holder names it
    for (const auto& [bundle, files] : holdings) {
        if (!notInstalled.count(bundle)) continue;
        for (const std::string& file : files)
            if (!installedFiles.count(file)) out.try_emplace(file, bundle);
    }
    return out;
}

std::string bundleplay::notInstalledMessage(const std::string& path, const std::string& bundle) {
    return path + " is in bundle '" + bundle + "', which is not installed: the game mounts it first (Bundles.mount), or turn off its "
                                               "Simulate Not Installed (Build Settings > Bundles)";
}

std::string bundleplay::extraPathFor(const std::string& path, const std::vector<std::string>& missing) {
    const std::string folder = playFolderOf(path);
    if (folder.empty()) return path;
    const auto others = std::count_if(missing.begin(), missing.end(), [&](const std::string& other) { return other != path && playFolderOf(other) == folder; });
    return others > 0 ? folder + "/*" : path;
}

// ---------------------------------------------------------------- PlayTrace

bool PlayTrace::merge(const std::string& bundle, const std::vector<PlayTraceEntry>& missing) {
    if (missing.empty()) return false;
    std::vector<PlayTraceEntry>& kept = bundles[bundle];
    bool added = false;
    for (const PlayTraceEntry& entry : missing) {
        if (kept.size() >= MAX_PER_BUNDLE) break;
        const bool known = std::any_of(kept.begin(), kept.end(), [&entry](const PlayTraceEntry& other) { return other.path == entry.path; });
        if (known) continue;
        kept.push_back(entry);
        added = true;
    }
    if (kept.empty()) bundles.erase(bundle);
    return added;
}

bool PlayTrace::prune(const std::function<bool(const std::string& bundle, const std::string& path)>& stillMissing) {
    bool changed = false;
    for (auto it = bundles.begin(); it != bundles.end();) {
        std::vector<PlayTraceEntry>& entries = it->second;
        const std::string& bundle = it->first;
        const size_t before = entries.size();
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const PlayTraceEntry& entry) { return !stillMissing(bundle, entry.path); }),
                      entries.end());
        changed = changed || entries.size() != before;
        if (entries.empty()) {
            it = bundles.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    return changed;
}

const std::vector<PlayTraceEntry>* PlayTrace::find(const std::string& bundle) const {
    const auto it = bundles.find(bundle);
    return it == bundles.end() ? nullptr : &it->second;
}

std::string PlayTrace::encode() const {
    nlohmann::json root = {{"version", VERSION}, {"bundles", nlohmann::json::object()}};
    for (const auto& [bundle, entries] : bundles) {
        nlohmann::json list = nlohmann::json::array();
        for (const PlayTraceEntry& entry : entries) list.push_back({{"path", entry.path}, {"scene", entry.scene}});
        root["bundles"][bundle] = list;
    }
    return root.dump(2) + "\n";
}

bool PlayTrace::parse(const std::string& text, PlayTrace& out) {
    out = PlayTrace();
    const nlohmann::json root = nlohmann::json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object() || !root.contains("version") || !root["version"].is_number_integer() ||
        root["version"].get<int>() != VERSION || !root.contains("bundles") || !root["bundles"].is_object())
        return false;
    for (const auto& [bundle, list] : root["bundles"].items()) {
        if (!list.is_array()) continue;
        std::vector<PlayTraceEntry> entries;
        for (const nlohmann::json& item : list) {
            if (!item.is_object() || !item.contains("path") || !item["path"].is_string()) continue;
            PlayTraceEntry entry;
            entry.path = item["path"].get<std::string>();
            if (item.contains("scene") && item["scene"].is_string()) entry.scene = item["scene"].get<std::string>();
            entries.push_back(std::move(entry));
        }
        out.merge(bundle, entries);
    }
    return true;
}

fs::path PlayTrace::fileOf(const fs::path& projectPath) {
    return projectPath / ".jasperengine" / "bundle-play-trace.json";
}

PlayTrace PlayTrace::load(const fs::path& projectPath) {
    PlayTrace trace;
    parse(playReadText(fileOf(projectPath)), trace);
    return trace;
}

io::WriteResult PlayTrace::save(const fs::path& projectPath) const {
    playRevision.fetch_add(1, std::memory_order_relaxed);
    return playWriteInternal(fileOf(projectPath), encode());
}

}  // namespace jasperengine::editor
