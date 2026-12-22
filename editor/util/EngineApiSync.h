// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The engine API snapshot a project builds against (Project::copyEngineApiToProject): the
// engine's API files copied into the project, only those whose contents changed, so reopening a
// project does not touch header timestamps and rebuild its C++ scripts. A manifest beside the
// snapshot keeps each file's size and modification time, so a file whose source and copy are both
// as the last sync left them is not read again (#503: reading every file on each open took
// minutes on a loaded host).

#include <filesystem>
#include <functional>

namespace jasperengine::editor::engineapi {

    struct SyncStats {
        int updated = 0;   // copies written (new or changed contents)
        int read = 0;      // sources read and compared
        int skipped = 0;   // sources unchanged since the last sync, not read
        int failed = 0;    // sources that could not be read
    };

    // Copies the files of `source` that `wanted` accepts (relative path) into `dest`, skipping the
    // directories `skipDir` names; `progress` runs once per directory entry. The manifest is a
    // regenerable cache: missing or unreadable, every file is read.
    SyncStats sync(const std::filesystem::path& source, const std::filesystem::path& dest, const std::filesystem::path& manifest,
                   const std::function<bool(const std::filesystem::path& dir)>& skipDir,
                   const std::function<bool(const std::filesystem::path& relative)>& wanted,
                   const std::function<void()>& progress);

}
