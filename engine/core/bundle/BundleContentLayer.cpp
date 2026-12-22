// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleContentLayer.h"

#include "Log.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace jasperengine::bundle {

namespace {

    // a file the layer serves read in ranges: an entry stored as it is, read from its pack (whose
    // first range read checks the whole entry's hash)
    class LayerEntryRange final : public ResourcePack::ContentRange {
    public:
        LayerEntryRange(std::shared_ptr<const BundlePack> owner, const PackEntry* item, std::shared_ptr<BundleCorruption> sink, int index,
                        std::string who)
            : pack(std::move(owner)), entry(item), corruption(std::move(sink)), bundle(index), name(std::move(who)) {}

        uint64_t size() const override { return entry->unpackedSize; }

        bool readRange(uint64_t from, unsigned char* dst, size_t count) const override {
            std::string error;
            if (pack->readRange(*entry, from, dst, count, &error)) return true;
            const std::string reason = name + ": " + error + ": download it again";
            Log::error("Bundles: %s", reason.c_str());
            corruption->report(bundle, reason);
            return false;
        }

    private:
        std::shared_ptr<const BundlePack> pack;
        const PackEntry* entry;
        std::shared_ptr<BundleCorruption> corruption;
        int bundle;
        std::string name;
    };

    // a compressed entry read in ranges anyway: unpacked once, served from memory
    class LayerMemoryRange final : public ResourcePack::ContentRange {
    public:
        explicit LayerMemoryRange(std::vector<uint8_t> data): bytes(std::move(data)) {}
        uint64_t size() const override { return bytes.size(); }
        bool readRange(uint64_t from, unsigned char* dst, size_t count) const override {
            if (from > bytes.size() || count > bytes.size() - from) return false;
            if (count > 0) std::memcpy(dst, bytes.data() + from, count);
            return true;
        }

    private:
        std::vector<uint8_t> bytes;
    };

    // the priority order of BundleTable.h, reversed: true when `a` is older than `b`
    bool layerOlder(const BundleCandidate& a, const BundleCandidate& b) {
        const BundleManifest& ma = *a.manifest;
        const BundleManifest& mb = *b.manifest;
        if (ma.buildStamp != mb.buildStamp) return ma.buildStamp < mb.buildStamp;
        if (ma.name != mb.name) return ma.name > mb.name;
        if (a.source != b.source) return a.source == BundleSource::File;
        if (a.path != b.path) return a.path > b.path;
        return a.handle > b.handle;
    }

    void layerAddChild(std::string_view path, const std::string& prefix, std::vector<ResourcePack::DirEntry>& out) {
        if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0) return;
        const size_t slash = path.find('/', prefix.size());
        ResourcePack::DirEntry entry;
        entry.name = std::string(path.substr(prefix.size(), slash == std::string_view::npos ? std::string_view::npos : slash - prefix.size()));
        entry.folder = slash != std::string_view::npos;
        out.push_back(std::move(entry));
    }

}

void BundleCorruption::report(int bundle, const std::string& reason) {
    std::lock_guard<std::mutex> lock(mutex);
    reasons.try_emplace(bundle, reason);
    reports.fetch_add(1, std::memory_order_acq_rel);
}

bool BundleCorruption::find(int bundle, std::string& reason) const {
    std::lock_guard<std::mutex> lock(mutex);
    const auto it = reasons.find(bundle);
    if (it == reasons.end()) return false;
    reason = it->second;
    return true;
}

BundleContentLayer::BundleContentLayer(std::shared_ptr<const BundleTable> table, std::vector<std::shared_ptr<const BundlePack>> openPacks,
                                       std::shared_ptr<BundleCorruption> sink)
    : snapshot(std::move(table)), packs(std::move(openPacks)), corruption(std::move(sink)) {
    const std::vector<BundleCandidate>& candidates = snapshot->candidates();
    for (const std::string_view key : snapshot->servedKeys()) {
        const ServedFile served = snapshot->find(key);
        if (!served || candidates[size_t(served.bundle)].source != BundleSource::File) continue;
        const BundlePack* pack = size_t(served.bundle) < packs.size() ? packs[size_t(served.bundle)].get() : nullptr;
        const PackEntry* entry = pack ? pack->find(key) : nullptr;
        if (!entry) continue;
        // keyed by the entry's own path: it lives as long as the pack
        routes.emplace(std::string_view(entry->path), Route{pack, entry, served.bundle});
        sortedKeys.push_back(std::string_view(entry->path));
    }
    std::sort(sortedKeys.begin(), sortedKeys.end());
    // R15, R16: what the build holds for an embedded bundle that is not active, and no active
    // bundle serves, is not content any more
    const std::vector<CandidateStatus>& statuses = snapshot->statuses();
    for (size_t i = 0; i < candidates.size(); i++) {
        if (candidates[i].source != BundleSource::Embedded || statuses[i].status == BundleStatus::Active) continue;
        for (const auto& [key, file] : candidates[i].manifest->files)
            if (!snapshot->find(key)) hidden.insert(std::string_view(key));
    }
}

const BundleContentLayer::Route* BundleContentLayer::route(std::string_view key) const {
    if (routes.empty()) return nullptr;
    const auto it = routes.find(key);
    return it == routes.end() ? nullptr : &it->second;
}

ResourcePack::ContentLayer::Hit BundleContentLayer::unrouted(std::string_view key) const {
    return !hidden.empty() && hidden.count(key) ? Hit::Failed : Hit::Build;
}

bool BundleContentLayer::hides(std::string_view key) const {
    return !hidden.empty() && hidden.count(key) > 0;
}

void BundleContentLayer::failed(int bundle, std::string_view key, const std::string& error) const {
    const BundleCandidate& candidate = snapshot->candidates()[size_t(bundle)];
    const std::string reason = "bundle '" + candidate.manifest->name + "' (" + candidate.path + "): " + std::string(key) + " is corrupt (" + error +
                               "): download the bundle again";
    Log::error("Bundles: %s", reason.c_str());
    corruption->report(bundle, reason);
}

ResourcePack::ContentLayer::Hit BundleContentLayer::contains(std::string_view key) const {
    return route(key) ? Hit::Served : unrouted(key);
}

ResourcePack::ContentLayer::Hit BundleContentLayer::size(std::string_view key, uint64_t& out) const {
    const Route* found = route(key);
    if (!found) return unrouted(key);
    out = found->entry->unpackedSize;
    return Hit::Served;
}

ResourcePack::ContentLayer::Hit BundleContentLayer::read(std::string_view key, std::vector<unsigned char>& out) const {
    const Route* found = route(key);
    if (!found) return unrouted(key);
    std::string error;
    if (found->pack->read(*found->entry, out, &error)) return Hit::Served;
    out.clear();
    failed(found->bundle, key, error);
    return Hit::Failed;
}

ResourcePack::ContentLayer::Hit BundleContentLayer::readOwned(std::string_view key, std::unique_ptr<unsigned char[]>& out, unsigned int& outSize) const {
    const Route* found = route(key);
    if (!found) return unrouted(key);
    const uint64_t size = found->entry->unpackedSize;
    if (size > UINT_MAX) {
        failed(found->bundle, key, "larger than a whole read takes");
        return Hit::Failed;
    }
    // (one byte more, as the build's packs give: a reader may terminate the text)
    std::unique_ptr<unsigned char[]> data(new unsigned char[static_cast<size_t>(size) + 1]);
    std::string error;
    if (!found->pack->read(*found->entry, data.get(), &error)) {
        failed(found->bundle, key, error);
        return Hit::Failed;
    }
    out = std::move(data);
    outSize = static_cast<unsigned int>(size);
    return Hit::Served;
}

ResourcePack::ContentLayer::Hit BundleContentLayer::view(std::string_view key, std::span<const uint8_t>& out) const {
    const Route* found = route(key);
    if (!found) return unrouted(key);
    // in place only where the pack lives in memory, stored as it is; elsewhere the caller reads
    return found->pack->view(*found->entry, out, nullptr) ? Hit::Served : Hit::Failed;
}

ResourcePack::ContentLayer::Hit BundleContentLayer::openRange(std::string_view key, std::shared_ptr<const ResourcePack::ContentRange>& out) const {
    const Route* found = route(key);
    if (!found) return unrouted(key);
    if (found->entry->method == PackMethod::Stored) {
        const BundleCandidate& candidate = snapshot->candidates()[size_t(found->bundle)];
        out = std::make_shared<LayerEntryRange>(packs[size_t(found->bundle)], found->entry, corruption, found->bundle,
                                                "bundle '" + candidate.manifest->name + "' (" + candidate.path + "): " + std::string(key));
        return Hit::Served;
    }
    std::vector<uint8_t> bytes;
    std::string error;
    if (!found->pack->read(*found->entry, bytes, &error)) {
        failed(found->bundle, key, error);
        return Hit::Failed;
    }
    out = std::make_shared<LayerMemoryRange>(std::move(bytes));
    return Hit::Served;
}

void BundleContentLayer::list(const std::string& prefix, std::vector<ResourcePack::DirEntry>& out) const {
    auto it = std::lower_bound(sortedKeys.begin(), sortedKeys.end(), std::string_view(prefix));
    for (; it != sortedKeys.end() && it->compare(0, prefix.size(), prefix) == 0; ++it) layerAddChild(*it, prefix, out);
}

bool BundleContentLayer::readCopy(int bundle, std::string_view key, std::vector<unsigned char>& out) const {
    const BundleCandidate& candidate = snapshot->candidates()[size_t(bundle)];
    if (candidate.source == BundleSource::Embedded) return ResourcePack::readBuild("content://" + std::string(key), out);
    const BundlePack* pack = size_t(bundle) < packs.size() ? packs[size_t(bundle)].get() : nullptr;
    const PackEntry* entry = pack ? pack->find(key) : nullptr;
    if (!entry) return false;
    std::string error;
    if (pack->read(*entry, out, &error)) return true;
    failed(bundle, key, error);
    return false;
}

long BundleContentLayer::readIndex(std::string_view key, const std::function<void(const std::string& text)>& each) const {
    const std::vector<BundleCandidate>& candidates = snapshot->candidates();
    const std::vector<CandidateStatus>& statuses = snapshot->statuses();
    struct Copy {
        int bundle;
        const BundleFile* file;
    };
    std::vector<Copy> copies;
    const std::string wanted(key);
    for (size_t i = 0; i < candidates.size(); i++) {
        if (statuses[i].status != BundleStatus::Active) continue;
        const auto found = candidates[i].manifest->files.find(wanted);
        if (found != candidates[i].manifest->files.end()) copies.push_back({int(i), &found->second});
    }
    if (copies.empty()) return -1;
    std::sort(copies.begin(), copies.end(), [&](const Copy& a, const Copy& b) { return layerOlder(candidates[size_t(a.bundle)], candidates[size_t(b.bundle)]); });
    long read = 0;
    for (size_t i = 0; i < copies.size(); i++) {
        // a copy of the same bytes as a newer one is that one (embedded bundles share the build's)
        bool later = false;
        for (size_t j = i + 1; j < copies.size() && !later; j++)
            later = !copies[i].file->sha256.empty() && copies[i].file->sha256 == copies[j].file->sha256;
        if (later) continue;
        std::vector<unsigned char> bytes;
        if (!readCopy(copies[i].bundle, key, bytes)) continue;
        each(std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
        read++;
    }
    return read;
}

PackContentLayer::PackContentLayer(std::shared_ptr<const BundlePack> pack, std::string who): source(std::move(pack)), name(std::move(who)) {}

void PackContentLayer::failed(std::string_view key, const std::string& error) const {
    const std::string reason = name + ": " + std::string(key) + " is corrupt (" + error + "): install the game again";
    Log::error("%s", reason.c_str());
    corruption->report(-1, reason);
}

ResourcePack::ContentLayer::Hit PackContentLayer::contains(std::string_view key) const {
    return source->find(key) ? Hit::Served : Hit::Build;
}

ResourcePack::ContentLayer::Hit PackContentLayer::size(std::string_view key, uint64_t& out) const {
    const PackEntry* entry = source->find(key);
    if (!entry) return Hit::Build;
    out = entry->unpackedSize;
    return Hit::Served;
}

ResourcePack::ContentLayer::Hit PackContentLayer::read(std::string_view key, std::vector<unsigned char>& out) const {
    const PackEntry* entry = source->find(key);
    if (!entry) return Hit::Build;
    std::string error;
    if (source->read(*entry, out, &error)) return Hit::Served;
    out.clear();
    failed(key, error);
    return Hit::Failed;
}

ResourcePack::ContentLayer::Hit PackContentLayer::readOwned(std::string_view key, std::unique_ptr<unsigned char[]>& out, unsigned int& outSize) const {
    const PackEntry* entry = source->find(key);
    if (!entry) return Hit::Build;
    if (entry->unpackedSize > UINT_MAX) {
        failed(key, "larger than a whole read takes");
        return Hit::Failed;
    }
    // (one byte more, as the other packs give: a reader may terminate the text)
    std::unique_ptr<unsigned char[]> data(new unsigned char[static_cast<size_t>(entry->unpackedSize) + 1]);
    std::string error;
    if (!source->read(*entry, data.get(), &error)) {
        failed(key, error);
        return Hit::Failed;
    }
    out = std::move(data);
    outSize = static_cast<unsigned int>(entry->unpackedSize);
    return Hit::Served;
}

ResourcePack::ContentLayer::Hit PackContentLayer::view(std::string_view key, std::span<const uint8_t>& out) const {
    const PackEntry* entry = source->find(key);
    if (!entry) return Hit::Build;
    // an encrypted entry is never viewed in place: the caller reads it
    return source->view(*entry, out, nullptr) ? Hit::Served : Hit::Failed;
}

ResourcePack::ContentLayer::Hit PackContentLayer::openRange(std::string_view key, std::shared_ptr<const ResourcePack::ContentRange>& out) const {
    const PackEntry* entry = source->find(key);
    if (!entry) return Hit::Build;
    if (entry->method == PackMethod::Stored) {
        out = std::make_shared<LayerEntryRange>(source, entry, corruption, -1, name + ": " + std::string(key));
        return Hit::Served;
    }
    std::vector<uint8_t> bytes;
    std::string error;
    if (!source->read(*entry, bytes, &error)) {
        failed(key, error);
        return Hit::Failed;
    }
    out = std::make_shared<LayerMemoryRange>(std::move(bytes));
    return Hit::Served;
}

void PackContentLayer::list(const std::string& prefix, std::vector<ResourcePack::DirEntry>& out) const {
    const std::vector<PackEntry>& entries = source->entries();
    auto it = std::lower_bound(entries.begin(), entries.end(), prefix, [](const PackEntry& entry, const std::string& wanted) { return entry.path < wanted; });
    for (; it != entries.end() && it->path.compare(0, prefix.size(), prefix) == 0; ++it) layerAddChild(it->path, prefix, out);
}

long PackContentLayer::readIndex(std::string_view, const std::function<void(const std::string& text)>&) const {
    // the build's own copy: ResourcePack reads it as any other file
    return -1;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
