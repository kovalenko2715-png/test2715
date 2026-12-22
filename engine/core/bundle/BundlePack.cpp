// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "bundle/BundlePack.h"

#include "System.h"
#include "io/JPak.h"
#include "io/watch/FileWatcher.h"

#include "zstd.h"

#include <algorithm>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace jasperengine::bundle {

    namespace {

        uint16_t packLe16(const uint8_t* p) {
            return static_cast<uint16_t>(p[0] | (p[1] << 8));
        }

        uint32_t packLe32(const uint8_t* p) {
            return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        }

        uint64_t packLe64(const uint8_t* p) {
            uint64_t value = 0;
            for (int i = 0; i < 8; i++) value |= (uint64_t)p[i] << (i * 8);
            return value;
        }

        bool packSeek(std::FILE* file, uint64_t offset) {
#ifdef _WIN32
            return _fseeki64(file, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
            return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
        }

        bool packFileSize(std::FILE* file, uint64_t& size) {
#ifdef _WIN32
            if (_fseeki64(file, 0, SEEK_END) != 0) return false;
            const __int64 end = _ftelli64(file);
#else
            if (fseeko(file, 0, SEEK_END) != 0) return false;
            const off_t end = ftello(file);
#endif
            if (end < 0) return false;
            size = static_cast<uint64_t>(end);
            return packSeek(file, 0);
        }

        std::FILE* packOpenFile(const std::filesystem::path& path) {
#ifdef _WIN32
            // the wide path (path.string() is the ANSI code page, which a user folder in another
            // script does not fit), and shared for deletion: Bundles.remove and the deletion of a
            // superseded build delete a file a pack holds open, which then goes when it is closed,
            // as on the other platforms (without it the deletion fails, and the file is mounted
            // again at the next start)
            const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) return nullptr;
            const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
            if (fd < 0) {
                CloseHandle(handle);
                return nullptr;
            }
            std::FILE* file = _fdopen(fd, "rb");
            if (!file) _close(fd);
            return file;
#else
            // the platform's open (UTF-8 paths)
            if (System::hasInstance()) return System::instance().platformFopen(watch::pathToUtf8(path).c_str(), "rb");
            return std::fopen(path.c_str(), "rb");
#endif
        }

        PackStatus packFail(std::string* error, PackStatus status, const std::string& message) {
            if (error) *error = message;
            return status;
        }

        bool packReadFail(std::string* error, const std::string& message) {
            if (error) *error = message;
            return false;
        }

        uint64_t packAlign(uint64_t offset) {
            return (offset + BundlePack::ALIGNMENT - 1) / BundlePack::ALIGNMENT * BundlePack::ALIGNMENT;
        }

        // a bounded cursor over a byte buffer: every take fails instead of running past the end
        struct PackCursor {
            const uint8_t* data;
            size_t size;
            size_t at = 0;

            bool has(size_t count) const { return size - at >= count; }
            bool u16(uint16_t& v) {
                if (!has(2)) return false;
                v = packLe16(data + at);
                at += 2;
                return true;
            }
            bool u32(uint32_t& v) {
                if (!has(4)) return false;
                v = packLe32(data + at);
                at += 4;
                return true;
            }
            bool u64(uint64_t& v) {
                if (!has(8)) return false;
                v = packLe64(data + at);
                at += 8;
                return true;
            }
            bool bytes(uint8_t* out, size_t count) {
                if (!has(count)) return false;
                std::memcpy(out, data + at, count);
                at += count;
                return true;
            }
            bool text(std::string& out) {
                uint16_t length = 0;
                if (!u16(length) || !has(length)) return false;
                out.assign(reinterpret_cast<const char*>(data + at), length);
                at += length;
                return true;
            }
        };

        // the bytes an entry's range read hashes at a time
        constexpr uint64_t VERIFY_CHUNK = 256 * 1024;

        // path length, offset, stored size, unpacked size, method, nonce, hash
        constexpr size_t MIN_INDEX_ENTRY_BYTES = 2 + 8 + 8 + 8 + 1 + 24 + 32;

    }

    BundlePack::BundlePack() = default;

    BundlePack::~BundlePack() {
        close();
    }

    void BundlePack::close() {
        if (file) std::fclose(file);
        file = nullptr;
        memory = {};
        fileBytes = 0;
        flags = 0;
        indexMethod = 0;
        indexOffset = 0;
        indexUnpacked = 0;
        indexNonce = {};
        dataStart = 0;
        storedIndex.clear();
        env = {};
        sig = {};
        digest = {};
        cipher.reset();
        list.clear();
        byPath.clear();
        verified.reset();
        open = false;
    }

    bool BundlePack::readAt(uint64_t offset, void* out, uint64_t size) const {
        if (size == 0) return true;
        if (offset > fileBytes || size > fileBytes - offset) return false;
        if (!memory.empty()) {
            std::memcpy(out, memory.data() + offset, static_cast<size_t>(size));
            return true;
        }
        if (!file) return false;
#if !defined(_WIN32)
        const int fd = fileno(file);
        if (fd >= 0) {
            uint8_t* dst = static_cast<uint8_t*>(out);
            uint64_t done = 0;
            while (done < size) {
                const ssize_t got = ::pread(fd, dst + done, static_cast<size_t>(size - done), static_cast<off_t>(offset + done));
                if (got <= 0) return false;
                done += static_cast<uint64_t>(got);
            }
            return true;
        }
#endif
        // a FILE without a descriptor (an Android asset): one reader at a time
        std::lock_guard<std::mutex> lock(fileMutex);
        return packSeek(file, offset) && std::fread(out, 1, static_cast<size_t>(size), file) == size;
    }

    PackStatus BundlePack::parse(uint64_t totalSize, std::string* error) {
        fileBytes = totalSize;
        uint8_t header[HEADER_BYTES];
        if (totalSize < 12 || !readAt(0, header, 12)) return packFail(error, PackStatus::NotAPack, "too small to be a bundle pack");
        if (std::memcmp(header, MAGIC, sizeof(MAGIC)) != 0) return packFail(error, PackStatus::NotAPack, "not a bundle pack (bad magic)");
        const uint32_t version = packLe32(header + 8);
        if (version < VERSION) {
            return packFail(error, PackStatus::NotAPack,
                            "a .jpak of format version " + std::to_string(version) + " (a content pack), not a bundle pack (version " +
                                std::to_string(VERSION) + ")");
        }
        if (version > VERSION) {
            return packFail(error, PackStatus::NeedsAppUpdate,
                            "a bundle pack of format version " + std::to_string(version) + "; this player reads version " +
                                std::to_string(VERSION) + " (needs_app_update)");
        }
        if (totalSize < HEADER_BYTES || !readAt(0, header, HEADER_BYTES)) return packFail(error, PackStatus::Corrupt, "truncated bundle pack header");
        flags = packLe32(header + 12);
        if ((flags & ~(FLAG_ENCRYPTED | FLAG_SIGNED)) != 0) {
            return packFail(error, PackStatus::NeedsAppUpdate, "a bundle pack with flags this player does not know (needs_app_update)");
        }
        const uint32_t envelopeBytes = packLe32(header + 16);
        indexMethod = packLe32(header + 20);
        indexOffset = packLe64(header + 24);
        const uint64_t indexStored = packLe64(header + 32);
        indexUnpacked = packLe64(header + 40);
        std::memcpy(indexNonce.data(), header + 48, indexNonce.size());

        if (envelopeBytes > MAX_ENVELOPE_BYTES || envelopeBytes > totalSize - HEADER_BYTES) {
            return packFail(error, PackStatus::Corrupt, "corrupt bundle pack envelope size");
        }
        if (indexMethod > static_cast<uint32_t>(PackMethod::Zstd)) return packFail(error, PackStatus::Corrupt, "corrupt bundle pack index method");
        dataStart = packAlign(HEADER_BYTES + envelopeBytes);
        const uint64_t trailerBytes = isSigned() ? TRAILER_BYTES : 0;
        // the index lies after the blobs and the file ends with it, or with the trailer after it
        if (indexOffset < dataStart || indexOffset % ALIGNMENT != 0 || indexOffset > totalSize || indexStored < sizeof(INDEX_CHECK) ||
            indexStored > MAX_INDEX_BYTES || indexStored > totalSize - indexOffset ||
            totalSize - indexOffset - indexStored != trailerBytes) {
            return packFail(error, PackStatus::Corrupt, "corrupt or truncated bundle pack (index or trailer out of place)");
        }
        if (indexUnpacked < 4 || indexUnpacked > MAX_INDEX_BYTES ||
            (indexMethod == static_cast<uint32_t>(PackMethod::Stored) && indexUnpacked != indexStored - sizeof(INDEX_CHECK))) {
            return packFail(error, PackStatus::Corrupt, "corrupt bundle pack index size");
        }

        std::vector<uint8_t> envelope(envelopeBytes);
        if (!readAt(HEADER_BYTES, envelope.data(), envelopeBytes)) return packFail(error, PackStatus::IoError, "cannot read the bundle pack envelope");
        PackCursor cursor{envelope.data(), envelope.size()};
        if (!cursor.u64(env.buildStamp) || !cursor.bytes(env.keyId.data(), env.keyId.size()) || !cursor.text(env.name) ||
            !cursor.text(env.platform) || !cursor.text(env.shaderLanguage) || cursor.at != envelope.size()) {
            return packFail(error, PackStatus::Corrupt, "corrupt bundle pack envelope");
        }
        if (!isEncrypted() && env.keyId != PackKeyId{}) {
            return packFail(error, PackStatus::Corrupt, "a clear bundle pack names a key (corrupt flags or envelope)");
        }

        storedIndex.resize(static_cast<size_t>(indexStored));
        if (!readAt(indexOffset, storedIndex.data(), indexStored)) return packFail(error, PackStatus::IoError, "cannot read the bundle pack index");
        if (isSigned()) {
            uint8_t trailer[TRAILER_BYTES];
            if (!readAt(indexOffset + indexStored, trailer, TRAILER_BYTES)) {
                return packFail(error, PackStatus::IoError, "cannot read the bundle pack signature");
            }
            if (std::memcmp(trailer, TRAILER_MAGIC, sizeof(TRAILER_MAGIC)) != 0) {
                return packFail(error, PackStatus::Corrupt, "corrupt bundle pack signature trailer");
            }
            const uint32_t trailerVersion = packLe32(trailer + 4);
            if (trailerVersion != TRAILER_VERSION) {
                return packFail(error, trailerVersion > TRAILER_VERSION ? PackStatus::NeedsAppUpdate : PackStatus::Corrupt,
                                "a bundle pack signature of version " + std::to_string(trailerVersion) + "; this player reads version " +
                                    std::to_string(TRAILER_VERSION) + (trailerVersion > TRAILER_VERSION ? " (needs_app_update)" : ""));
            }
            std::memcpy(sig.keyId.data(), trailer + 8, sig.keyId.size());
            std::memcpy(sig.signature.data(), trailer + 16, sig.signature.size());
        }
        Sha256 hasher;
        hasher.update(header, HEADER_BYTES);
        hasher.update(envelope.data(), envelope.size());
        hasher.update(storedIndex.data(), storedIndex.size());
        digest = hasher.finish();
        open = true;
        if (isEncrypted()) return PackStatus::Ok;
        std::vector<uint8_t> index = std::move(storedIndex);
        storedIndex.clear();
        const PackStatus status = parseIndex(std::move(index), error);
        if (status != PackStatus::Ok) open = false;
        return status;
    }

    PackStatus BundlePack::parseIndex(std::vector<uint8_t> stored, std::string* error) {
        if (std::memcmp(stored.data(), INDEX_CHECK, sizeof(INDEX_CHECK)) != 0) {
            return isEncrypted() ? packFail(error, PackStatus::WrongKey, "the key does not open this bundle pack (bad_key)")
                                 : packFail(error, PackStatus::Corrupt, "corrupt bundle pack index");
        }
        std::vector<uint8_t> plain;
        const uint8_t* payload = stored.data() + sizeof(INDEX_CHECK);
        const size_t payloadBytes = stored.size() - sizeof(INDEX_CHECK);
        if (indexMethod == static_cast<uint32_t>(PackMethod::Zstd)) {
            const unsigned long long recorded = ZSTD_getFrameContentSize(payload, payloadBytes);
            if (recorded != indexUnpacked) return packFail(error, PackStatus::Corrupt, "corrupt bundle pack index (compressed size)");
            plain.resize(static_cast<size_t>(indexUnpacked));
            const size_t written = ZSTD_decompress(plain.data(), plain.size(), payload, payloadBytes);
            if (ZSTD_isError(written) || written != plain.size()) {
                return packFail(error, PackStatus::Corrupt, "corrupt bundle pack index (does not decompress)");
            }
        } else {
            plain.assign(payload, payload + payloadBytes);
        }

        PackCursor cursor{plain.data(), plain.size()};
        uint32_t count = 0;
        cursor.u32(count);
        if (count > (plain.size() - 4) / MIN_INDEX_ENTRY_BYTES) return packFail(error, PackStatus::Corrupt, "corrupt bundle pack index count");
        std::vector<PackEntry> entries;
        entries.reserve(count);
        std::unordered_map<std::string, size_t> paths;
        std::unordered_map<std::string, std::string> folded;
        uint64_t blobsEnd = dataStart;
        for (uint32_t i = 0; i < count; i++) {
            PackEntry entry;
            uint8_t method = 0;
            if (!cursor.text(entry.path) || !cursor.u64(entry.offset) || !cursor.u64(entry.storedSize) || !cursor.u64(entry.unpackedSize) ||
                !cursor.bytes(&method, 1) || !cursor.bytes(entry.nonce.data(), entry.nonce.size()) ||
                !cursor.bytes(entry.sha256.data(), entry.sha256.size())) {
                return packFail(error, PackStatus::Corrupt, "truncated bundle pack index");
            }
            const std::string illegal = JPak::checkPath(entry.path);
            if (!illegal.empty()) return packFail(error, PackStatus::Corrupt, "illegal bundle pack entry \"" + entry.path + "\": " + illegal);
            if (!entries.empty() && !(entries.back().path < entry.path)) {
                return packFail(error, PackStatus::Corrupt, "bundle pack entries out of order at \"" + entry.path + "\"");
            }
            if (method > static_cast<uint8_t>(PackMethod::Zstd)) {
                return packFail(error, PackStatus::Corrupt, "bundle pack entry \"" + entry.path + "\" has an unknown method");
            }
            entry.method = static_cast<PackMethod>(method);
            if (entry.offset < blobsEnd || entry.offset % ALIGNMENT != 0 || entry.offset > indexOffset ||
                entry.storedSize > indexOffset - entry.offset) {
                return packFail(error, PackStatus::Corrupt, "bundle pack entry \"" + entry.path + "\" lies outside the blobs");
            }
            const bool sizesFit = entry.method == PackMethod::Stored ? entry.unpackedSize == entry.storedSize
                                                                     : entry.unpackedSize <= MAX_ZSTD_UNPACKED_BYTES && entry.storedSize > 0;
            // a 32-bit player cannot hold more than size_t counts
            if (!sizesFit || static_cast<uint64_t>(static_cast<size_t>(entry.unpackedSize)) != entry.unpackedSize) {
                return packFail(error, PackStatus::Corrupt, "bundle pack entry \"" + entry.path + "\" has impossible sizes");
            }
            blobsEnd = entry.offset + entry.storedSize;
            const std::string key = JPak::foldCase(entry.path);
            auto clash = folded.find(key);
            if (clash != folded.end()) {
                return packFail(error, PackStatus::Corrupt,
                                "bundle pack entries \"" + clash->second + "\" and \"" + entry.path + "\" differ only in case");
            }
            folded.emplace(key, entry.path);
            paths.emplace(entry.path, entries.size());
            entries.push_back(std::move(entry));
        }
        if (cursor.at != plain.size()) return packFail(error, PackStatus::Corrupt, "bundle pack index size does not match its entries");
        list = std::move(entries);
        byPath = std::move(paths);
        verified.reset(new std::atomic<bool>[list.size()]);
        for (size_t i = 0; i < list.size(); i++) verified[i].store(false, std::memory_order_relaxed);
        return PackStatus::Ok;
    }

    PackStatus BundlePack::openFile(const std::filesystem::path& path, std::string* error) {
        close();
        file = packOpenFile(path);
        if (!file) return packFail(error, PackStatus::IoError, "cannot open " + watch::pathToUtf8(path));
        uint64_t size = 0;
        if (!packFileSize(file, size)) {
            close();
            return packFail(error, PackStatus::IoError, "cannot size " + watch::pathToUtf8(path));
        }
        const PackStatus status = parse(size, error);
        if (status != PackStatus::Ok) close();
        return status;
    }

    PackStatus BundlePack::openMemory(std::span<const uint8_t> bytes, std::string* error) {
        close();
        if (bytes.empty()) return packFail(error, PackStatus::NotAPack, "empty bundle pack");
        memory = bytes;
        const PackStatus status = parse(bytes.size(), error);
        if (status != PackStatus::Ok) close();
        return status;
    }

    PackStatus BundlePack::unlock(std::shared_ptr<const PackCipher> key, std::string* error) {
        if (!open) return packFail(error, PackStatus::IoError, "no bundle pack is open");
        if (!isEncrypted() || cipher) return PackStatus::Ok;
        if (!key) return packFail(error, PackStatus::WrongKey, "no key given for an encrypted bundle pack");
        std::vector<uint8_t> index = storedIndex;
        key->apply(indexNonce, 0, index);
        const PackStatus status = parseIndex(std::move(index), error);
        if (status == PackStatus::Ok) {
            cipher = std::move(key);
            storedIndex.clear();
            storedIndex.shrink_to_fit();
        }
        return status;
    }

    bool BundlePack::clearBlock(std::vector<uint8_t>& out) const {
        out.clear();
        if (!open || indexOffset < dataStart + 12) return false;
        uint8_t head[12];
        if (!readAt(dataStart, head, sizeof(head)) || std::memcmp(head, CLEAR_BLOCK_MAGIC, sizeof(CLEAR_BLOCK_MAGIC)) != 0) return false;
        const uint32_t length = packLe32(head + 8);
        if (length > MAX_CLEAR_BLOCK_BYTES || length > indexOffset - dataStart - 12) return false;
        out.resize(length);
        if (!readAt(dataStart + 12, out.data(), length)) {
            out.clear();
            return false;
        }
        return true;
    }

    const PackEntry* BundlePack::find(std::string_view path) const {
        auto it = byPath.find(std::string(path));
        return it == byPath.end() ? nullptr : &list[it->second];
    }

    size_t BundlePack::indexOf(const PackEntry& entry) const {
        if (list.empty() || &entry < list.data() || &entry >= list.data() + list.size()) return SIZE_MAX;
        return static_cast<size_t>(&entry - list.data());
    }

    bool BundlePack::read(const PackEntry& entry, uint8_t* out, std::string* error) const {
        if (indexOf(entry) == SIZE_MAX) return packReadFail(error, "\"" + entry.path + "\" is not an entry of this bundle pack");
        std::vector<uint8_t> compressed;
        uint8_t* stored = out;
        if (entry.method == PackMethod::Zstd) {
            compressed.resize(static_cast<size_t>(entry.storedSize));
            stored = compressed.data();
        }
        if (!readAt(entry.offset, stored, entry.storedSize)) return packReadFail(error, "cannot read bundle pack entry \"" + entry.path + "\"");
        Sha256 hasher;
        hasher.update(stored, static_cast<size_t>(entry.storedSize));
        if (hasher.finish() != entry.sha256) {
            return packReadFail(error, "bundle pack entry \"" + entry.path + "\" is corrupt (SHA-256 mismatch)");
        }
        if (cipher) cipher->apply(entry.nonce, 0, std::span<uint8_t>(stored, static_cast<size_t>(entry.storedSize)));
        if (entry.method == PackMethod::Zstd) {
            const unsigned long long recorded = ZSTD_getFrameContentSize(compressed.data(), compressed.size());
            const size_t written = recorded == entry.unpackedSize
                                       ? ZSTD_decompress(out, static_cast<size_t>(entry.unpackedSize), compressed.data(), compressed.size())
                                       : 0;
            if (recorded != entry.unpackedSize || ZSTD_isError(written) || written != entry.unpackedSize) {
                return packReadFail(error, "bundle pack entry \"" + entry.path + "\" does not decompress to its recorded size");
            }
        }
        return true;
    }

    bool BundlePack::read(const PackEntry& entry, std::vector<uint8_t>& out, std::string* error) const {
        out.resize(static_cast<size_t>(entry.unpackedSize));
        if (!read(entry, out.data(), error)) {
            out.clear();
            return false;
        }
        return true;
    }

    bool BundlePack::read(std::string_view path, std::vector<uint8_t>& out, std::string* error) const {
        const PackEntry* entry = find(path);
        if (!entry) {
            out.clear();
            return packReadFail(error, "no bundle pack entry \"" + std::string(path) + "\"");
        }
        return read(*entry, out, error);
    }

    bool BundlePack::verifyWhole(size_t index, std::string* error) const {
        if (verified[index].load(std::memory_order_acquire)) return true;
        const PackEntry& entry = list[index];
        Sha256 hasher;
        if (!memory.empty()) {
            hasher.update(memory.data() + static_cast<size_t>(entry.offset), static_cast<size_t>(entry.storedSize));
        } else {
            std::vector<uint8_t> chunk(static_cast<size_t>(std::min<uint64_t>(VERIFY_CHUNK, entry.storedSize)));
            for (uint64_t done = 0; done < entry.storedSize;) {
                const uint64_t take = std::min<uint64_t>(chunk.size(), entry.storedSize - done);
                if (!readAt(entry.offset + done, chunk.data(), take)) {
                    return packReadFail(error, "cannot read bundle pack entry \"" + entry.path + "\"");
                }
                hasher.update(chunk.data(), static_cast<size_t>(take));
                done += take;
            }
        }
        if (hasher.finish() != entry.sha256) {
            return packReadFail(error, "bundle pack entry \"" + entry.path + "\" is corrupt (SHA-256 mismatch)");
        }
        verified[index].store(true, std::memory_order_release);
        return true;
    }

    bool BundlePack::readRange(const PackEntry& entry, uint64_t from, uint8_t* dst, uint64_t count, std::string* error) const {
        const size_t index = indexOf(entry);
        if (index == SIZE_MAX) return packReadFail(error, "\"" + entry.path + "\" is not an entry of this bundle pack");
        if (entry.method != PackMethod::Stored) {
            return packReadFail(error, "bundle pack entry \"" + entry.path + "\" is compressed and cannot be read in ranges");
        }
        if (from > entry.storedSize || count > entry.storedSize - from) {
            return packReadFail(error, "range past the end of bundle pack entry \"" + entry.path + "\"");
        }
        if (!verifyWhole(index, error)) return false;
        if (!readAt(entry.offset + from, dst, count)) return packReadFail(error, "cannot read bundle pack entry \"" + entry.path + "\"");
        if (cipher) cipher->apply(entry.nonce, from, std::span<uint8_t>(dst, static_cast<size_t>(count)));
        return true;
    }

    bool BundlePack::view(const PackEntry& entry, std::span<const uint8_t>& out, std::string* error) const {
        const size_t index = indexOf(entry);
        if (index == SIZE_MAX) return packReadFail(error, "\"" + entry.path + "\" is not an entry of this bundle pack");
        if (memory.empty()) return packReadFail(error, "a file-backed bundle pack has no in-place view");
        if (entry.method != PackMethod::Stored || isEncrypted()) {
            return packReadFail(error, "bundle pack entry \"" + entry.path + "\" is compressed or encrypted and has no in-place view");
        }
        if (!verifyWhole(index, error)) return false;
        out = memory.subspan(static_cast<size_t>(entry.offset), static_cast<size_t>(entry.storedSize));
        return true;
    }

}

#endif  // JASPERENGINE_BUNDLES_ENABLED
