// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Unpacking a pinned toolchain archive (editor/toolchains/Toolchains.h): .zip, .tar, .tar.gz / .tgz and .tar.zst, the
// formats of the Android SDK packages, Temurin, emsdk's tag and the Linux toolchain. The caller unpacks into a
// temporary folder it renames into place; this refuses, before writing it, every entry that would land outside that
// folder (an absolute name, "..", a link whose target leaves it) and every entry outside the archive's pinned top
// folder.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor::toolchains {

    struct UnpackOptions {
        std::string strip;                       // the archive's one top folder, left out ("" for none)
        const std::atomic<bool>* cancel = nullptr;
        // bytes of the archive read so far, and its size
        std::function<void(uint64_t done, uint64_t total)> progress;
    };

    // the kind from the name: "zip" "tar" "tar.gz" "tar.zst", "" for another
    std::string archiveKind(const std::string& fileName);

    // Unpacks `archive` (of `kind`, archiveKind of its URL's name) into `destination` (made). false + error when it
    // is refused, damaged, cannot be written, or cancel turned true ("cancelled"); what was written stays for the
    // caller to remove with its temporary folder.
    bool unpackArchive(const std::filesystem::path& archive, const std::string& kind, const std::filesystem::path& destination,
                       const UnpackOptions& options, std::string& error);

}
