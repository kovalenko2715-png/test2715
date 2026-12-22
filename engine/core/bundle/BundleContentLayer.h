// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The content bundles' layer over the build (docs/specs/content-bundles.md R16, R26, R28, R35):
// one immutable snapshot of a BundleTable, installed in ResourcePack, through which every read of
// asset://, lua://, shader://, content:// and asset-relative paths goes. A pack key served by a
// bundle file is read from that file's pack (its stored bytes checked against the signed hash
// first); a key served by an embedded bundle, or by none, is the build's, read as without
// bundles (an embedded bundle's files are the build's content). One hash lookup per query.
//
// R15, R16: a key only an embedded bundle that is not active holds (the build's older copy of a
// bundle a newer file replaced, or one the table refused) is hidden: the build still has the
// file, but no read, existence check or listing sees it, as no read sees a superseded file's.
//
// A mount builds a new snapshot; the old one stays alive (the runtime keeps every snapshot of a
// session, and a range reader keeps its pack), since a worker may be reading through it.
//
// PackContentLayer serves one whole pack the same way: a protected build's content pack (R50),
// which ResourcePack reads in place of content.jpak, under the bundles' layer.

#include "Export.h"
#include "BundlePack.h"
#include "BundleTable.h"
#include "io/ResourcePack.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace jasperengine::bundle {

    // The bundles a read found corrupt (R28), from any thread
    class JASPERENGINE_API BundleCorruption {
    public:
        // the first failure of a candidate is kept: it names the entry
        void report(int bundle, const std::string& reason);
        bool find(int bundle, std::string& reason) const;
        uint64_t count() const { return reports.load(std::memory_order_acquire); }

    private:
        mutable std::mutex mutex;
        std::map<int, std::string> reasons;
        std::atomic<uint64_t> reports{0};
    };

    class JASPERENGINE_API BundleContentLayer final : public ResourcePack::ContentLayer {
    public:
        // `packs`: by candidate of `table`, the open pack of each active bundle file (null for an
        // embedded bundle and for a candidate that is not active)
        BundleContentLayer(std::shared_ptr<const BundleTable> table, std::vector<std::shared_ptr<const BundlePack>> packs,
                           std::shared_ptr<BundleCorruption> corruption);

        // the pack keys a bundle file serves (none: the layer changes nothing)
        size_t fileServedCount() const { return routes.size(); }
        // the build's keys it hides
        size_t hiddenCount() const { return hidden.size(); }
        const BundleTable& table() const { return *snapshot; }

        Hit contains(std::string_view key) const override;
        Hit size(std::string_view key, uint64_t& out) const override;
        Hit read(std::string_view key, std::vector<unsigned char>& out) const override;
        Hit readOwned(std::string_view key, std::unique_ptr<unsigned char[]>& out, unsigned int& outSize) const override;
        Hit view(std::string_view key, std::span<const uint8_t>& out) const override;
        Hit openRange(std::string_view key, std::shared_ptr<const ResourcePack::ContentRange>& out) const override;
        void list(const std::string& prefix, std::vector<ResourcePack::DirEntry>& out) const override;
        long readIndex(std::string_view key, const std::function<void(const std::string& text)>& each) const override;
        bool hides(std::string_view key) const override;

        // The bytes of a pack key as `bundle`'s own copy (an embedded bundle's from the build), for
        // the Lua views, the String Tables and the indexes; false (a corrupt copy reported) when it
        // cannot be read
        bool readCopy(int bundle, std::string_view key, std::vector<unsigned char>& out) const;

    private:
        struct Route {
            const BundlePack* pack = nullptr;
            const PackEntry* entry = nullptr;
            int bundle = -1;
        };

        const Route* route(std::string_view key) const;
        // a key no route serves: the build's, or none for a hidden one
        Hit unrouted(std::string_view key) const;
        void failed(int bundle, std::string_view key, const std::string& error) const;

        std::shared_ptr<const BundleTable> snapshot;
        std::vector<std::shared_ptr<const BundlePack>> packs;
        std::shared_ptr<BundleCorruption> corruption;
        std::unordered_map<std::string_view, Route> routes;
        std::vector<std::string_view> sortedKeys;
        // keyed by the snapshot's manifests' own strings
        std::unordered_set<std::string_view> hidden;
    };

    // Every entry of one pack, read as a bundle file's are (its stored bytes checked against their
    // hash, decrypted, decompressed); a key the pack does not hold is left to the loose files
    class JASPERENGINE_API PackContentLayer final : public ResourcePack::ContentLayer {
    public:
        // `name` names the pack in a read's error ("the content pack")
        PackContentLayer(std::shared_ptr<const BundlePack> pack, std::string name);

        const BundlePack& pack() const { return *source; }

        Hit contains(std::string_view key) const override;
        Hit size(std::string_view key, uint64_t& out) const override;
        Hit read(std::string_view key, std::vector<unsigned char>& out) const override;
        Hit readOwned(std::string_view key, std::unique_ptr<unsigned char[]>& out, unsigned int& outSize) const override;
        Hit view(std::string_view key, std::span<const uint8_t>& out) const override;
        Hit openRange(std::string_view key, std::shared_ptr<const ResourcePack::ContentRange>& out) const override;
        void list(const std::string& prefix, std::vector<ResourcePack::DirEntry>& out) const override;
        long readIndex(std::string_view key, const std::function<void(const std::string& text)>& each) const override;

    private:
        void failed(std::string_view key, const std::string& error) const;

        std::shared_ptr<const BundlePack> source;
        std::string name;
        std::shared_ptr<BundleCorruption> corruption = std::make_shared<BundleCorruption>();
    };

}
