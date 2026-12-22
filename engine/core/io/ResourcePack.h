// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef RESOURCEPACK_H
#define RESOURCEPACK_H

#include "Export.h"
#include "JPak.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine {

    // The packed content Data::open() and File::open() read through (the editor never opens a
    // pack: it mounts none). Two formats:
    //  - a .jpak v1 content pack (JPak.h; docs/specs/S30-shipping.md D6): what Build Settings >
    //    Pack Content writes (content.jpak), found next to the executable or mounted by the
    //    player (the web player mounts the one it fetched, in memory);
    //  - the older "resources.pak" (DXPK1, obfuscated), still read.
    // Keys are the pack's paths: asset://x is "assets/x", shader://x "assets/shaders/x", lua://x
    // "lua/x", content://x "x" (game.json, cooked scenes), a plain relative path "assets/<path>".
    // Every query asks the .jpak first, then resources.pak. ContentFiles (ContentFiles.h) adds the
    // loose files behind them; File::open and Data::open read in that same order.
    class JASPERENGINE_API ResourcePack {
    public:
        struct DirEntry {
            std::string name;
            bool folder = false;
        };

        // Paths are the ones Data::open() takes: asset://, lua://, shader://, content:// or
        // asset-relative
        // (a view: nothing is made of the path while nothing is mounted, as File::open asks on
        // every read)
        static bool contains(std::string_view path);
        // the unpacked size of an entry, false when the pack does not hold it
        static bool size(const std::string& path, uint64_t& outSize);
        // Adds to `out` the files and folders directly in a content folder ("shader://",
        // "asset://images") that the packs hold, each name once; false when they hold nothing there
        static bool list(const std::string& dir, std::vector<DirEntry>& out);
        static bool read(const std::string& path, std::vector<unsigned char>& outData);
        // The entry's bytes in place, where the content pack lives in memory (the web): no copy to
        // read, none to keep. False elsewhere; a caller then reads.
        static bool view(const std::string& path, std::span<const uint8_t>& out);
        // Data::open can take ownership directly, without copying the packed bytes. `refused`: the
        // layer holds the file and its read failed (a corrupt bundle entry): no loose file stands in
        static bool readOwned(const std::string& path, std::unique_ptr<unsigned char[]>& outData,
                              unsigned int& outSize, bool* refused = nullptr);

        // A file the layer serves, read in parts (a video, a streamed sound)
        class JASPERENGINE_API ContentRange {
        public:
            virtual ~ContentRange() = default;
            virtual uint64_t size() const = 0;
            virtual bool readRange(uint64_t from, unsigned char* dst, size_t count) const = 0;
        };

        // Content bundles (docs/specs/content-bundles.md R16, R26): what mounted bundle files serve
        // in place of the build. Asked first by every query here, with the pack key; Build leaves the
        // key to the packs and the loose files as without a layer, Failed ends the query (the layer
        // logged why). A layer is immutable once set and called from any thread: a mount sets another.
        class JASPERENGINE_API ContentLayer {
        public:
            enum class Hit : uint8_t { Build, Served, Failed };
            virtual ~ContentLayer() = default;
            virtual Hit contains(std::string_view key) const = 0;
            virtual Hit size(std::string_view key, uint64_t& out) const = 0;
            virtual Hit read(std::string_view key, std::vector<unsigned char>& out) const = 0;
            virtual Hit readOwned(std::string_view key, std::unique_ptr<unsigned char[]>& out, unsigned int& outSize) const = 0;
            virtual Hit view(std::string_view key, std::span<const uint8_t>& out) const = 0;
            virtual Hit openRange(std::string_view key, std::shared_ptr<const ContentRange>& out) const = 0;
            // adds the files and folders directly under a folder key ("assets/shaders/", "" the root)
            virtual void list(const std::string& prefix, std::vector<DirEntry>& out) const = 0;
            // every copy of an index the active bundles hold, oldest first; -1 when none holds it
            virtual long readIndex(std::string_view key, const std::function<void(const std::string& text)>& each) const = 0;
            // a key the build holds that no read may see (only a bundle that is not active has it):
            // every query above answers Failed for it, and the loose files behind the packs are
            // not looked at either (hidden())
            virtual bool hides(std::string_view) const { return false; }
        };
        // The layer (nullptr: none, the default: one atomic load per query). The caller keeps it
        // alive while any read may still use it; setting it changes contentGeneration.
        static void setContentLayer(const ContentLayer* layer);
        static const ContentLayer* contentLayer();
        // Whether the layer hides the path (ContentLayer::hides): readers of loose files ask it
        // before they open one; one atomic load without a layer
        static bool hidden(std::string_view path);
        // The build's own copy of a file, the layer passed by (what an embedded bundle holds)
        static bool readBuild(const std::string& path, std::vector<unsigned char>& out);

        // Mounts a content pack before anything reads (replacing one mounted earlier): a file, or
        // memory the caller keeps alive. False with a message when it is not a valid pack.
        static bool mountContentPack(const std::filesystem::path& path, std::string* error = nullptr);
        static bool mountContentPack(std::span<const uint8_t> bytes, std::string* error = nullptr);
        // Takes the content pack away (a mounted one or the one found beside the executable): reads
        // go to the loose files. A RangeReader open on it keeps reading it.
        static void unmountContentPack();
        static const JPak* contentPack();
        // A protected build's content pack (docs/specs/content-bundles.md R50): pack format version 2,
        // encrypted, found or mounted as content.jpak is and opened by the content key vault
        // (bundle/ContentKeyVault.h). It serves the build's files in place of a .jpak, under the
        // bundles' layer. A build without one pays nothing for it.
        static bool hasProtectedContent();
        // why a protected content pack was found and could not be opened ("" when none failed)
        static std::string protectedContentError();
        // Changes whenever what is mounted changes (mountContentPack, unmountContentPack), never
        // otherwise: a cache of what the content holds (a lookup that found nothing, an index read
        // once) keeps the value it was made at and is made again when it differs. One atomic load.
        static uint64_t contentGeneration();
        // the pack key of a path (empty: no pack holds it, e.g. data:// or an absolute path)
        static std::string packKey(const std::string& path);
        // A packed entry read in parts (videos, streamed files: their readers ask for positions,
        // never the whole file in memory): open() gives the entry's size; readRange() the bytes
        // [from, from + count) of the entry. A .jpak range is not hash-checked (JPak::readRange).
        class JASPERENGINE_API RangeReader {
        public:
            ~RangeReader();
            bool open(const std::string& path);
            uint64_t size() const { return entrySize; }
            bool readRange(uint64_t from, unsigned char* dst, size_t count);
            // open() failed because the layer holds the file and could not read it
            bool refused() const { return layerRefused; }
        private:
            // a bundle file's entry (the content layer's)
            std::shared_ptr<const ContentRange> layerRange;
            bool layerRefused = false;
            // a .jpak's entry; the pack lives while it is read, a mount after open() notwithstanding
            std::shared_ptr<const JPak> pack;
            const JPak::Entry* packEntry = nullptr;
            // resources.pak's
            void* file = nullptr;
            uint64_t entryOffset = 0;
            uint64_t entrySize = 0;
            uint8_t key = 0;
            uint32_t shift = 0;
        };
    };

}

#endif
