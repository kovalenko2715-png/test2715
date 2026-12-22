// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef CONTENTFILES_H
#define CONTENTFILES_H

#include "Export.h"
#include "ResourcePack.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace jasperengine {

    // The game's content as every reader sees it, whatever holds it: asset://, lua://, shader://,
    // content:// and asset-relative paths are looked for in what ResourcePack mounted first, then
    // as loose files (FileData::getSystemPath; inside the APK on Android, through platformFopen).
    // data:// and absolute paths are never packed: they are the file system's alone. File::open
    // and Data::open read in the same order, so a reader that opens its files through them needs
    // nothing more; one that asks whether a file is there, how large it is or what a folder holds
    // asks here, never std::filesystem (tools/check_content_reads.py keeps it so).
    class JASPERENGINE_API ContentFiles {
    public:
        using Entry = ResourcePack::DirEntry;

        // a file (not a folder) at the path
        static bool exists(const std::string& path);
        static bool size(const std::string& path, uint64_t& outSize);
        // the whole file
        static bool read(const std::string& path, std::vector<unsigned char>& out);
        // the file's bytes in place where its pack lives in memory (the web): no copy; false
        // elsewhere, and the caller reads
        static bool view(const std::string& path, std::span<const uint8_t>& out);
        // The files and folders directly in a content folder: the packs' and the loose folder's,
        // each name once, sorted (byte order); false when neither has the folder. Android's APK
        // folders cannot be listed: there only the packs' are.
        static bool list(const std::string& dir, std::vector<Entry>& out);

        // An index the content holds (the asset map, the cooked texture and model indexes...):
        // `each` gets the text of every copy of it, oldest first, so a reader that keeps the
        // later entry per key merges them; how many copies there were (0: none). Without bundles the
        // one copy Data::open finds; with bundles every active bundle's copy (content bundles R26).
        static size_t readIndex(const std::string& path, const std::function<void(const std::string& text)>& each);

        // ResourcePack::contentGeneration: what a cache of the content compares
        static uint64_t generation() { return ResourcePack::contentGeneration(); }
    };

}

#endif
