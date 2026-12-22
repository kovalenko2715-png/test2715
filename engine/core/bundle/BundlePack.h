// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Pack format version 2 (docs/specs/content-bundles.md, Deviations "One pack format for every
// bundle"): the one container of every `.jbundle` and of a protected build's content pack. Readers
// of version 1 (JPak) refuse it by their version check; this reader refuses version 1.
//
//   header    72 bytes
//     0   "JPAK\0\0\0\0"
//     8   u32 version (2)
//     12  u32 flags: bit 0 encrypted, bit 1 signed (a trailer follows the index); others zero
//     16  u32 envelope bytes (E)
//     20  u32 index method: 0 stored, 1 Zstandard
//     24  u64 index offset
//     32  u64 index stored bytes
//     40  u64 index unpacked bytes (the plain index below)
//     48  u8[24] index nonce
//   envelope  E bytes at 72, always clear (R52): u64 build stamp, u8[16] id of the key that
//             opens the pack (all zero when clear), then name, platform and shader language,
//             each a u16 length and UTF-8. A protected build's content pack has an empty name.
//   clear block  optional, only in a protected build's content pack (R59: the transformed key block
//             of engine/core/bundle/ContentKeyVault.h): at the 16-byte aligned offset after the
//             envelope, "JPAKCLR\0", u32 length, then the bytes. Not covered by the signed digest:
//             such a pack is never signed (the app's own packaging vouches for it, R28).
//   blobs     each entry's stored bytes at a 16-byte aligned offset, in path order, zero padding
//             between; the first at or after 72 + E (and after the clear block)
//   index     at a 16-byte aligned offset after the last blob. Stored bytes: "JPAKIDX\0" then the
//             plain index (Zstandard-compressed when the header says so), the whole encrypted
//             with the index nonce when the pack is, so a wrong key fails on those 8 bytes and the
//             paths and the number of files are not readable without the key (R50).
//             Plain index: u32 count, then per entry, in strictly ascending byte order of path:
//             u16 path length, path, u64 offset, u64 stored size, u64 unpacked size, u8 method
//             (0 stored, 1 Zstandard), u8[24] nonce, u8[32] SHA-256 of the stored bytes
//   trailer   only when signed, 80 bytes, and the file ends with it: "JSIG", u32 trailer version
//             (1), u8[8] signer key id, u8[64] signature of the signed digest
//
// Little endian. An entry's stored bytes are its bytes, compressed with Zstandard (one frame that
// records its size) when that saves at least 5% and it is not read in ranges (R49), then
// encrypted with its nonce from offset 0 when the pack is encrypted (R51). The signed digest is
// the SHA-256 of the header, the envelope and the stored index bytes; the index holds the SHA-256
// of every entry's stored bytes, so that one digest vouches for every byte (R27, R28). Paths follow
// JPak's legal-path rule and stay unique when case-folded. The editor writes packs
// (editor/bundle/BundlePackWriter); tools/jpak.py lists a clear one.
//
// The reader never trusts a pack by itself: it reports the signature and the digest it covers,
// and the caller verifies them. Every read checks the stored bytes' SHA-256 before it decrypts or
// decompresses them. Reads may run on any number of threads at once; open, unlock and close may not
// run beside them.

#include "Export.h"
#include "util/Sha256.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jasperengine::bundle {

    using PackNonce = std::array<uint8_t, 24>;
    using PackKeyId = std::array<uint8_t, 16>;
    using PackSignerId = std::array<uint8_t, 8>;
    using PackSignatureBytes = std::array<uint8_t, 64>;

    // A seekable stream cipher under one key (ChaCha20 or the like, BundleCrypto): XORs the key
    // stream of `nonce`, from `byteOffset` on, into `data`, so applying it twice restores the
    // bytes and a range is decrypted from any position. Called from several threads at once.
    struct PackCipher {
        virtual ~PackCipher() = default;
        virtual void apply(std::span<const uint8_t, 24> nonce, uint64_t byteOffset, std::span<uint8_t> data) const = 0;
    };

    // The writer's nonce for an entry, from its pack path and the SHA-256 of its plain bytes (the
    // index's is asked with an empty path). Deterministic, so the same input gives the same pack.
    using PackNonceSource = std::function<PackNonce(std::string_view path, std::span<const uint8_t, 32> sha256OfPlainBytes)>;

    enum class PackMethod : uint8_t { Stored = 0, Zstd = 1 };

    // What a pack says about itself before any key (R52)
    struct PackEnvelope {
        std::string name;
        uint64_t buildStamp = 0;
        std::string platform;
        std::string shaderLanguage;
        PackKeyId keyId{};
    };

    struct PackSignature {
        PackSignerId keyId{};
        PackSignatureBytes signature{};
    };

    enum class PackStatus {
        Ok,
        // not a pack of this format (bad magic, a version 1 pack, too small)
        NotAPack,
        // a newer version, flag or trailer version than this reader knows
        NeedsAppUpdate,
        // a length, offset, size or path out of bounds, or a truncated file
        Corrupt,
        // the cipher does not open the index
        WrongKey,
        IoError,
    };

    struct PackEntry {
        std::string path;
        uint64_t offset = 0;
        uint64_t storedSize = 0;
        uint64_t unpackedSize = 0;
        PackMethod method = PackMethod::Stored;
        PackNonce nonce{};
        Sha256::Digest sha256{};
    };

    class JASPERENGINE_API BundlePack {
    public:
        static constexpr char MAGIC[8] = {'J', 'P', 'A', 'K', 0, 0, 0, 0};
        static constexpr uint32_t VERSION = 2;
        static constexpr size_t HEADER_BYTES = 72;
        static constexpr uint64_t ALIGNMENT = 16;
        static constexpr uint32_t FLAG_ENCRYPTED = 1;
        static constexpr uint32_t FLAG_SIGNED = 2;
        static constexpr char INDEX_CHECK[8] = {'J', 'P', 'A', 'K', 'I', 'D', 'X', 0};
        static constexpr char TRAILER_MAGIC[4] = {'J', 'S', 'I', 'G'};
        static constexpr uint32_t TRAILER_VERSION = 1;
        static constexpr size_t TRAILER_BYTES = 80;
        // bounds a hostile header or index cannot get past
        static constexpr uint64_t MAX_ENVELOPE_BYTES = 4096;
        static constexpr uint64_t MAX_INDEX_BYTES = 64ull << 20;
        // a Zstandard entry unpacks to at most this (the writer stores larger files as they are)
        static constexpr uint64_t MAX_ZSTD_UNPACKED_BYTES = 1ull << 30;
        static constexpr char CLEAR_BLOCK_MAGIC[8] = {'J', 'P', 'A', 'K', 'C', 'L', 'R', 0};
        static constexpr uint64_t MAX_CLEAR_BLOCK_BYTES = 64 * 1024;

        BundlePack();
        ~BundlePack();
        BundlePack(const BundlePack&) = delete;
        BundlePack& operator=(const BundlePack&) = delete;

        // Parses the header, envelope, index bytes and trailer, without a key; a clear pack's
        // index too. Positional reads through System::platformFopen (an Android asset works).
        PackStatus openFile(const std::filesystem::path& path, std::string* error = nullptr);
        // the bytes stay owned by the caller and must outlive the pack (the web)
        PackStatus openMemory(std::span<const uint8_t> bytes, std::string* error = nullptr);
        void close();
        bool isOpen() const { return open; }

        const PackEnvelope& envelope() const { return env; }
        bool isEncrypted() const { return (flags & FLAG_ENCRYPTED) != 0; }
        bool isSigned() const { return (flags & FLAG_SIGNED) != 0; }
        // encrypted and not unlocked yet: no entries
        bool isLocked() const { return open && isEncrypted() && !cipher; }
        // nullptr when the pack is not signed
        const PackSignature* signature() const { return isSigned() ? &sig : nullptr; }
        // what the signature signs; the caller verifies it against its public keys
        const Sha256::Digest& signedDigest() const { return digest; }
        // the clear block after the envelope (a protected build's content pack); false when the
        // pack has none
        bool clearBlock(std::vector<uint8_t>& out) const;

        // Decrypts and parses an encrypted pack's index; WrongKey when `key` does not open it.
        // Ok at once on a clear pack.
        PackStatus unlock(std::shared_ptr<const PackCipher> key, std::string* error = nullptr);

        const std::vector<PackEntry>& entries() const { return list; }
        const PackEntry* find(std::string_view path) const;

        // The entry's unpacked bytes: its stored bytes checked against their SHA-256, decrypted,
        // decompressed. False with a message naming the entry when missing, unreadable or corrupt.
        // `entry` must come from this pack's entries().
        bool read(const PackEntry& entry, std::vector<uint8_t>& out, std::string* error = nullptr) const;
        bool read(std::string_view path, std::vector<uint8_t>& out, std::string* error = nullptr) const;
        // exactly entry.unpackedSize bytes into `out`
        bool read(const PackEntry& entry, uint8_t* out, std::string* error = nullptr) const;
        // `count` bytes of an entry stored uncompressed, from byte `from` of it (video, streamed
        // sound). The first range read of an entry checks the whole entry's hash, streamed.
        bool readRange(const PackEntry& entry, uint64_t from, uint8_t* dst, uint64_t count, std::string* error = nullptr) const;
        // the entry's bytes in place: memory packs, entries stored uncompressed and unencrypted;
        // checked once, on the first view or range read
        bool view(const PackEntry& entry, std::span<const uint8_t>& out, std::string* error = nullptr) const;

    private:
        PackStatus parse(uint64_t totalSize, std::string* error);
        PackStatus parseIndex(std::vector<uint8_t> stored, std::string* error);
        bool readAt(uint64_t offset, void* out, uint64_t size) const;
        // the entry's position in `list`, or SIZE_MAX when it is not one of this pack's
        size_t indexOf(const PackEntry& entry) const;
        bool verifyWhole(size_t index, std::string* error) const;

        bool open = false;
        std::FILE* file = nullptr;
        std::span<const uint8_t> memory;
        uint64_t fileBytes = 0;
        uint32_t flags = 0;
        uint32_t indexMethod = 0;
        uint64_t indexOffset = 0;
        uint64_t indexUnpacked = 0;
        PackNonce indexNonce{};
        uint64_t dataStart = 0;
        std::vector<uint8_t> storedIndex;
        PackEnvelope env;
        PackSignature sig;
        Sha256::Digest digest{};
        std::shared_ptr<const PackCipher> cipher;
        std::vector<PackEntry> list;
        std::unordered_map<std::string, size_t> byPath;
        mutable std::mutex fileMutex;
        // set once an entry's whole stored bytes matched their hash (range reads, views)
        std::unique_ptr<std::atomic<bool>[]> verified;
    };

}
