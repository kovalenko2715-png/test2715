// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Writes pack format version 2 (engine/core/bundle/BundlePack.h): every `.jbundle` and a
// protected build's content pack. add() compresses (R49) and encrypts (R51) files on worker
// threads, after which each file's stored size and SHA-256 are known (the bundle manifest lists
// them, and is itself added last); write() lays the pack out in path order, signs its digest
// through the caller (R27) and publishes it through AtomicFile. The same files, options, nonces and
// stamp give the same bytes (R10).

#include "bundle/BundlePack.h"
#include "util/Sha256.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct BundlePackInput {
        // the pack path (JPak's legal-path rule, unique when case-folded)
        std::string path;
        // the file to pack; when empty, `bytes` are packed
        std::filesystem::path source;
        std::vector<uint8_t> bytes;
        // video, streamed sound: stored uncompressed so it can be read from any position
        bool readInRanges = false;
    };

    // Signs the pack's digest (BundlePack::signedDigest); false with a message to fail the write.
    using BundlePackSigner = std::function<bool(const Sha256::Digest& digest, jasperengine::bundle::PackSignature& signature, std::string& error)>;

    struct BundlePackOptions {
        // keyId names the key of `cipher`; all zero for a clear pack
        jasperengine::bundle::PackEnvelope envelope;
        // set: an encrypted pack; needs `nonces`
        std::shared_ptr<const jasperengine::bundle::PackCipher> cipher;
        jasperengine::bundle::PackNonceSource nonces;
        // set: a signed pack (its trailer holds the signature)
        BundlePackSigner sign;
        // a protected build's content pack: the clear block after the envelope (BundlePack.h);
        // empty: none. Only an unsigned pack takes one
        std::vector<uint8_t> clearBlock;
        // Zstandard's level: the decoding speed does not depend on it
        int compressionLevel = 19;
    };

    struct BundlePackEntryStats {
        std::string path;
        uint64_t storedBytes = 0;
        uint64_t unpackedBytes = 0;
        jasperengine::bundle::PackMethod method = jasperengine::bundle::PackMethod::Stored;
        // of the stored bytes (compressed, then encrypted), as the index records it
        Sha256::Digest sha256{};
    };

    struct BundlePackStats {
        // in path order
        std::vector<BundlePackEntryStats> entries;
        uint64_t fileBytes = 0;
        // what the trailer's signature signs
        Sha256::Digest signedDigest{};
        // of the whole written file
        Sha256::Digest fileSha256{};
    };

    class BundlePackWriter {
    public:
        explicit BundlePackWriter(BundlePackOptions options);
        ~BundlePackWriter();
        BundlePackWriter(const BundlePackWriter&) = delete;
        BundlePackWriter& operator=(const BundlePackWriter&) = delete;

        // Compresses and encrypts the files on worker threads. Files read in ranges (and files
        // too large to compress) are streamed: read again by write(), which fails if they changed.
        // False with a message naming the file; nothing of a failed call is kept.
        bool add(std::vector<BundlePackInput> inputs, std::string& error);
        // what add() has produced so far, in path order
        std::vector<BundlePackEntryStats> entries() const;
        // the pack of every added file, written through AtomicFile
        bool write(const std::filesystem::path& output, BundlePackStats& stats, std::string& error);

    private:
        struct Item;
        BundlePackOptions options;
        std::vector<std::unique_ptr<Item>> items;
    };

}
