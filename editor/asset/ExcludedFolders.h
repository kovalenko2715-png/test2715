// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Excluded Folders (docs/specs/excluded-folders.md, issue #515): the open project's folders no
// editor scan enters. One predicate for every walker of the project tree: the shared skip
// predicates (Project::isNonAssetDir, ProjectChecks::isSkippedDir, AssetTypes::isSkippedDirectoryAt,
// AssetTypes::isExcludedFile) call it, and so does the file watcher (watch::setExcludedPredicate).

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    class ExcludedFolders {
    public:
        // The open project's root and its Excluded Folders globs (Project: when a project opens
        // and when the setting changes). Any thread.
        static void set(const std::filesystem::path& projectRoot, const std::vector<std::string>& globs);
        // No project, or none excluded
        static void clear();
        static std::vector<std::string> globs();
        // Bumped by every set: a listing compares it to know it must list again
        static uint64_t version();

        // `path` absolute, or relative to the project root. False for a path outside the
        // project, so a walker of another tree can ask too. A folder is excluded when an entry
        // names it or a folder above it; a file likewise.
        static bool isExcluded(const std::filesystem::path& path);
        // A project-relative generic path ("docs/shots/a.png"); "" and "." are the root (never)
        static bool isExcludedRelative(const std::string& projectRelative);
        // The entry that excludes the path ("" when none): what a message names
        static std::string coveringGlob(const std::filesystem::path& path);
    };

}
