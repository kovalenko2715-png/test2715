// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleCatalogFile.h"

#include "json.hpp"

#include <algorithm>
#include <cstring>

namespace jasperengine::bundle {

namespace {

    uint32_t catalogFileRead32(const uint8_t* at) {
        return uint32_t(at[0]) | uint32_t(at[1]) << 8 | uint32_t(at[2]) << 16 | uint32_t(at[3]) << 24;
    }

    uint64_t catalogFileRead64(const uint8_t* at) {
        uint64_t value = 0;
        for (int i = 7; i >= 0; i--) value = (value << 8) | at[i];
        return value;
    }

    void catalogFilePut32(uint8_t* at, uint32_t value) {
        for (int i = 0; i < 4; i++) at[i] = static_cast<uint8_t>(value >> (i * 8));
    }

    void catalogFilePut64(uint8_t* at, uint64_t value) {
        for (int i = 0; i < 8; i++) at[i] = static_cast<uint8_t>(value >> (i * 8));
    }

    std::string catalogFileHex(const KeyId& id) {
        static const char digits[] = "0123456789abcdef";
        std::string text;
        for (uint8_t byte : id) {
            text += digits[byte >> 4];
            text += digits[byte & 15];
        }
        return text;
    }

}

const char* catalogFileStatusName(CatalogFileStatus status) {
    switch (status) {
        case CatalogFileStatus::Ok: return "ok";
        case CatalogFileStatus::NotACatalog: return "not_a_catalog";
        case CatalogFileStatus::NeedsAppUpdate: return "needs_app_update";
        case CatalogFileStatus::BadSignature: return "bad_signature";
        case CatalogFileStatus::Locked: return "locked";
        case CatalogFileStatus::Malformed: return "malformed";
    }
    return "malformed";
}

bool readCatalogEnvelope(std::span<const uint8_t> bytes, CatalogFileInfo& info, std::string& error) {
    if (bytes.size() < CatalogFileLayout::HEADER_BYTES || std::memcmp(bytes.data(), CatalogFileLayout::MAGIC, 4) != 0) {
        error = "not a bundle catalog (.jcatalog): it does not start with JCAT";
        return false;
    }
    info = CatalogFileInfo();
    info.version = catalogFileRead32(bytes.data() + 4);
    info.flags = catalogFileRead32(bytes.data() + 8);
    std::memcpy(info.signer.data(), bytes.data() + CatalogFileLayout::SIGNER_OFFSET, info.signer.size());
    const uint8_t* signature = bytes.data() + CatalogFileLayout::SIGNATURE_OFFSET;
    info.isSigned = info.signer != KeyId{} || std::any_of(signature, signature + 64, [](uint8_t byte) { return byte != 0; });
    return true;
}

Sha256::Digest catalogSignedDigest(std::span<const uint8_t> bytes) {
    Sha256 hash;
    const size_t head = std::min<size_t>(bytes.size(), CatalogFileLayout::SIGNATURE_OFFSET);
    hash.update(bytes.data(), head);
    if (bytes.size() > CatalogFileLayout::NONCE_OFFSET)
        hash.update(bytes.data() + CatalogFileLayout::NONCE_OFFSET, bytes.size() - CatalogFileLayout::NONCE_OFFSET);
    return hash.finish();
}

CatalogReadResult readCatalogFile(std::span<const uint8_t> bytes, const CatalogReadOptions& options) {
    CatalogReadResult result;
    if (!readCatalogEnvelope(bytes, result.info, result.error)) {
        result.status = CatalogFileStatus::NotACatalog;
        return result;
    }
    if (result.info.version > CatalogFileLayout::VERSION || (result.info.flags & ~CatalogFileLayout::FLAG_ENCRYPTED) != 0) {
        result.status = CatalogFileStatus::NeedsAppUpdate;
        result.error = "the bundle catalog is envelope version " + std::to_string(result.info.version) +
                       " with flags " + std::to_string(result.info.flags) + ", newer than this player reads: the game needs an app update";
        return result;
    }
    const uint64_t payloadBytes = catalogFileRead64(bytes.data() + 108);
    if (payloadBytes > CatalogFileLayout::MAX_PAYLOAD_BYTES || payloadBytes != bytes.size() - CatalogFileLayout::HEADER_BYTES) {
        result.status = CatalogFileStatus::Malformed;
        result.error = "the bundle catalog is truncated or damaged (its payload size does not match the file): download it again";
        return result;
    }

    // R66: the signature first, on the stored bytes
    if (!result.info.isSigned) {
        if (!options.allowUnsigned) {
            result.status = CatalogFileStatus::BadSignature;
            result.error = "the bundle catalog is not signed: export it again from a project with a signing key "
                           "(only a Development Build started with --allow-unsigned-bundles reads an unsigned one)";
            return result;
        }
    } else {
        const Sha256::Digest digest = catalogSignedDigest(bytes);
        Ed25519Signature signature{};
        std::memcpy(signature.data(), bytes.data() + CatalogFileLayout::SIGNATURE_OFFSET, signature.size());
        bool verified = false;
        bool known = false;
        for (const Ed25519PublicKey& key : options.publicKeys) {
            if (keyId(key) != result.info.signer) continue;
            known = true;
            if (ed25519Verify(key, std::span<const uint8_t>(digest.data(), digest.size()), signature)) {
                verified = true;
                break;
            }
        }
        if (!verified) {
            result.status = CatalogFileStatus::BadSignature;
            result.error = known ? "the bundle catalog's signature does not match its bytes: it was changed after the export; export it again"
                                 : "the bundle catalog is signed by key " + catalogFileHex(result.info.signer) +
                                       ", which this game does not list: export it with the project's signing key, or ship a build that lists that key";
            return result;
        }
    }

    const std::span<const uint8_t> stored = bytes.subspan(CatalogFileLayout::HEADER_BYTES);
    std::vector<uint8_t> payload(stored.size());
    if (!stored.empty()) std::memcpy(payload.data(), stored.data(), stored.size());
    if (result.info.encrypted()) {
        if (!options.cipher) {
            result.status = CatalogFileStatus::Locked;
            result.error = "the bundle catalog is encrypted with the project's content key (Protect Content), which was not given";
            return result;
        }
        PackNonce nonce{};
        std::memcpy(nonce.data(), bytes.data() + CatalogFileLayout::NONCE_OFFSET, nonce.size());
        options.cipher->apply(nonce, 0, std::span<uint8_t>(payload.data(), payload.size()));
    }

    const std::string_view text(reinterpret_cast<const char*>(payload.data()), payload.size());
    const nlohmann::json parsed = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
    const int major = parsed.is_object() && parsed.contains("schemaMajor") && parsed["schemaMajor"].is_number_integer() ? parsed["schemaMajor"].get<int>() : 0;
    if (major > BundleCatalog::SCHEMA_MAJOR) {
        result.status = CatalogFileStatus::NeedsAppUpdate;
        result.error = "the bundle catalog is schema " + std::to_string(major) + ", this player reads " +
                       std::to_string(BundleCatalog::SCHEMA_MAJOR) + ": the game needs an app update to read it";
        return result;
    }
    if (!BundleCatalog::fromJson(text, result.catalog, result.error)) {
        result.status = CatalogFileStatus::Malformed;
        if (result.info.encrypted()) result.error += " (or the content key given is not the one it was encrypted with)";
        return result;
    }
    result.status = CatalogFileStatus::Ok;
    return result;
}

std::vector<uint8_t> encodeCatalogFile(std::span<const uint8_t> payload, uint32_t flags, const CipherNonce& nonce) {
    std::vector<uint8_t> file(CatalogFileLayout::HEADER_BYTES, 0);
    std::memcpy(file.data(), CatalogFileLayout::MAGIC, 4);
    catalogFilePut32(file.data() + 4, CatalogFileLayout::VERSION);
    catalogFilePut32(file.data() + 8, flags);
    std::memcpy(file.data() + CatalogFileLayout::NONCE_OFFSET, nonce.data(), nonce.size());
    catalogFilePut64(file.data() + 108, payload.size());
    // (resize and copy: GCC 11 reads insert() from a span as an over-read)
    file.resize(CatalogFileLayout::HEADER_BYTES + payload.size());
    if (!payload.empty()) std::memcpy(file.data() + CatalogFileLayout::HEADER_BYTES, payload.data(), payload.size());
    return file;
}

void setCatalogSignature(std::vector<uint8_t>& file, const KeyId& signer, const Ed25519Signature& signature) {
    if (file.size() < CatalogFileLayout::HEADER_BYTES) return;
    std::memcpy(file.data() + CatalogFileLayout::SIGNER_OFFSET, signer.data(), signer.size());
    std::memcpy(file.data() + CatalogFileLayout::SIGNATURE_OFFSET, signature.data(), signature.size());
}

}

#endif  // JASPERENGINE_BUNDLES_ENABLED
