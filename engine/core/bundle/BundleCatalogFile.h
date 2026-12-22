// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The `.jcatalog` file (docs/specs/content-bundles.md R65, R66, D35): the catalog's JSON
// (BundleCatalog.h) in a small signed envelope, so a game trusts what it compares before it
// downloads anything. The export writes it (editor/bundle/BundleExport); a player and
// `bundle info` read it here.
//
//   0    "JCAT"
//   4    u32 version (1)
//   8    u32 flags: bit 0 encrypted (the payload is the catalog under the project's content key,
//        Protect Content, R65); the others zero
//   12   u8[8]  signer key id (BundleCrypto keyId); all zero: unsigned
//   20   u8[64] Ed25519 signature of the signed digest; all zero: unsigned
//   84   u8[24] the payload's nonce when encrypted, zero when clear
//   108  u64 payload bytes (P)
//   116  payload, P bytes, and the file ends there
//
// Little endian. The signed digest is the SHA-256 of every byte of the file but the signature
// (bytes 0 to 19, then 84 to the end): the payload, its flags and its nonce are all vouched for, and
// a signature is checked before anything is decrypted or parsed.

#include "Export.h"
#include "BundleCatalog.h"
#include "BundleCrypto.h"
#include "BundlePack.h"
#include "util/Sha256.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace jasperengine::bundle {

    struct CatalogFileLayout {
        static constexpr char MAGIC[4] = {'J', 'C', 'A', 'T'};
        static constexpr uint32_t VERSION = 1;
        static constexpr uint32_t FLAG_ENCRYPTED = 1;
        static constexpr size_t SIGNER_OFFSET = 12;
        static constexpr size_t SIGNATURE_OFFSET = 20;
        static constexpr size_t NONCE_OFFSET = 84;
        static constexpr size_t HEADER_BYTES = 116;
        // a catalog lists bundles, not files: far below this
        static constexpr uint64_t MAX_PAYLOAD_BYTES = 16ull << 20;
    };

    enum class CatalogFileStatus : uint8_t {
        Ok,
        NotACatalog,        // no JCAT magic, or too short to hold the header
        NeedsAppUpdate,     // a newer envelope version or flag, or a newer catalog schema major
        BadSignature,       // unsigned, signed by a key not given, or changed since it was signed
        Locked,             // encrypted, and no cipher was given
        Malformed,          // the envelope's sizes disagree, or the payload is not a catalog
    };
    // "ok", "not_a_catalog", "needs_app_update", "bad_signature", "locked", "malformed"
    JASPERENGINE_API const char* catalogFileStatusName(CatalogFileStatus status);

    struct CatalogFileInfo {
        uint32_t version = 0;
        uint32_t flags = 0;
        KeyId signer{};
        bool isSigned = false;
        bool encrypted() const { return (flags & CatalogFileLayout::FLAG_ENCRYPTED) != 0; }
    };

    struct CatalogReadOptions {
        // the public keys a signature may be from (a player's embedded ones, the project's)
        std::vector<Ed25519PublicKey> publicKeys;
        // a Development Build started with --allow-unsigned-bundles (R66); a release player never
        bool allowUnsigned = false;
        // opens an encrypted catalog (the content key, Protect Content); null: none
        const PackCipher* cipher = nullptr;
    };

    struct CatalogReadResult {
        CatalogFileStatus status = CatalogFileStatus::NotACatalog;
        CatalogFileInfo info;
        BundleCatalog catalog;
        // names the cause and the fix; empty when Ok
        std::string error;
        bool ok() const { return status == CatalogFileStatus::Ok; }
    };

    // The envelope alone (bundle info prints it whatever the signature says); false when the
    // bytes are not a catalog file this reader knows
    JASPERENGINE_API bool readCatalogEnvelope(std::span<const uint8_t> bytes, CatalogFileInfo& info, std::string& error);
    // The signed digest of a catalog file (the signature's bytes are not part of it)
    JASPERENGINE_API Sha256::Digest catalogSignedDigest(std::span<const uint8_t> bytes);
    // Verifies the signature against `options.publicKeys`, decrypts, parses (R66)
    JASPERENGINE_API CatalogReadResult readCatalogFile(std::span<const uint8_t> bytes, const CatalogReadOptions& options);

    // The file of `payload` with zero signature fields (the signer fills them, signCatalogFile):
    // flags and nonce as given; the payload as stored (encrypted already when the flag says so)
    JASPERENGINE_API std::vector<uint8_t> encodeCatalogFile(std::span<const uint8_t> payload, uint32_t flags, const CipherNonce& nonce);
    // Writes the signer and the signature into an encoded file
    JASPERENGINE_API void setCatalogSignature(std::vector<uint8_t>& file, const KeyId& signer, const Ed25519Signature& signature);

}
