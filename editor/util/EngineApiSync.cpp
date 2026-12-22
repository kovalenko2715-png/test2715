// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "EngineApiSync.h"

#include "Out.h"
#include "util/FileUtils.h"

#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <string>

using namespace jasperengine;

// a named namespace: the editor's unity build puts other files' helpers beside these
namespace jasperengine::editor::engineapi {

namespace fs = std::filesystem;

// what a file was at the last sync: its size and modification time
struct Stamp {
    uintmax_t size = 0;
    int64_t mtime = 0;
    bool operator==(const Stamp& other) const { return size == other.size && mtime == other.mtime; }
};

struct ManifestEntry {
    Stamp source;
    Stamp copy;
};

bool stampOf(const fs::path& path, Stamp& out) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    if (ec) return false;
    const fs::file_time_type time = fs::last_write_time(path, ec);
    if (ec) return false;
    out.size = size;
    out.mtime = static_cast<int64_t>(time.time_since_epoch().count());
    return true;
}

// "<source size> <source mtime> <copy size> <copy mtime> <relative path>" per line
std::map<std::string, ManifestEntry> readManifest(const fs::path& manifest) {
    std::map<std::string, ManifestEntry> entries;
    std::ifstream in(manifest, std::ios::in | std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        ManifestEntry entry;
        std::string relative;
        if (!(fields >> entry.source.size >> entry.source.mtime >> entry.copy.size >> entry.copy.mtime)) continue;
        fields.get();
        std::getline(fields, relative);
        if (!relative.empty()) entries[relative] = entry;
    }
    return entries;
}

SyncStats sync(const fs::path& source, const fs::path& dest, const fs::path& manifest,
               const std::function<bool(const fs::path& dir)>& skipDir,
               const std::function<bool(const fs::path& relative)>& wanted,
               const std::function<void()>& progress) {
    SyncStats stats;
    const std::map<std::string, ManifestEntry> before = readManifest(manifest);
    std::map<std::string, ManifestEntry> after;
    for (auto it = fs::recursive_directory_iterator(source); it != fs::recursive_directory_iterator(); ++it) {
        const fs::directory_entry& dirEntry = *it;
        if (progress) progress();
        if (dirEntry.is_directory() && skipDir && skipDir(dirEntry.path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (!dirEntry.is_regular_file()) continue;
        const fs::path relPath = fs::relative(dirEntry.path(), source);
        if (wanted && !wanted(relPath)) continue;
        const std::string key = relPath.generic_string();
        const fs::path destPath = dest / relPath;

        ManifestEntry now;
        const bool sourceStamped = stampOf(dirEntry.path(), now.source);
        // unchanged on both sides since the last sync: nothing to read (a copy edited or removed by
        // hand has another stamp, and is written again)
        auto known = before.find(key);
        if (sourceStamped && known != before.end() && known->second.source == now.source && stampOf(destPath, now.copy) &&
            known->second.copy == now.copy) {
            after[key] = now;
            stats.skipped++;
            continue;
        }

        std::error_code folderError;
        FileUtils::createDirectories(destPath.parent_path(), folderError);
        std::ifstream sourceFile(dirEntry.path(), std::ios::in | std::ios::binary);
        if (!sourceFile) {
            Out::warning("Failed to read engine API source file: %s", dirEntry.path().string().c_str());
            stats.failed++;
            continue;
        }
        const std::string sourceContent((std::istreambuf_iterator<char>(sourceFile)), std::istreambuf_iterator<char>());
        stats.read++;
        const FileUtils::WriteResult written = FileUtils::writeFile(destPath, sourceContent);
        if (written == FileUtils::WriteResult::Written) stats.updated++;
        if (written != FileUtils::WriteResult::Failed && sourceStamped && stampOf(destPath, now.copy)) after[key] = now;
    }

    std::string text;
    for (const auto& [relative, entry] : after) {
        text += std::to_string(entry.source.size) + " " + std::to_string(entry.source.mtime) + " " + std::to_string(entry.copy.size) +
                " " + std::to_string(entry.copy.mtime) + " " + relative + "\n";
    }
    if (FileUtils::writeFile(manifest, text) == FileUtils::WriteResult::Failed) {
        Out::warning("Could not write the engine API manifest %s: the next open reads every file again", manifest.string().c_str());
    }
    return stats;
}

}
