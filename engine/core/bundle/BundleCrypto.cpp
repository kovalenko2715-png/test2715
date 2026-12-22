// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleCrypto.h"

#include "util/Sha256.h"

#include "monocypher.h"
#include "monocypher-ed25519.h"

#include <cstring>

using namespace jasperengine;

namespace {

    // the kind byte of deriveKey and deriveNonce: two derivations of one label and data differ
    constexpr uint8_t bundleDeriveKindKey = 1;
    constexpr uint8_t bundleDeriveKindNonce = 2;

    void bundleDerive(uint8_t* out, size_t outSize, uint8_t kind, const bundle::CipherKey& key, std::string_view label,
                      std::span<const uint8_t> data) {
        // the label's length makes (label, data) one unambiguous string: "ab" + "c" is not "a" + "bc"
        uint8_t header[9];
        header[0] = kind;
        const uint64_t labelSize = label.size();
        for (int i = 0; i < 8; i++) {
            header[1 + i] = static_cast<uint8_t>(labelSize >> (8 * i));
        }
        crypto_blake2b_ctx context;
        crypto_blake2b_keyed_init(&context, outSize, key.data(), key.size());
        crypto_blake2b_update(&context, header, sizeof(header));
        crypto_blake2b_update(&context, reinterpret_cast<const uint8_t*>(label.data()), label.size());
        crypto_blake2b_update(&context, data.data(), data.size());
        // (final wipes the context: no copy of the key stays on the stack)
        crypto_blake2b_final(&context, out);
    }

}

bool bundle::ed25519Verify(const bundle::Ed25519PublicKey& publicKey, std::span<const uint8_t> message,
                           const bundle::Ed25519Signature& signature) {
    return crypto_ed25519_check(signature.data(), publicKey.data(), message.data(), message.size()) == 0;
}

bundle::KeyId bundle::keyId(const bundle::Ed25519PublicKey& publicKey) {
    Sha256 hash;
    hash.update(publicKey.data(), publicKey.size());
    const Sha256::Digest digest = hash.finish();
    bundle::KeyId id;
    std::memcpy(id.data(), digest.data(), id.size());
    return id;
}

bundle::StreamCipher::StreamCipher(const CipherKey& key, const CipherNonce& nonce) {
    // XChaCha20 is ChaCha20 under HChaCha20(key, nonce[0..16)) with nonce[16..24): derived once
    // here, so a read of a few bytes costs one block, not a subkey derivation too
    crypto_chacha20_h(subKey, key.data(), nonce.data());
    std::memcpy(nonceTail, nonce.data() + 16, sizeof(nonceTail));
}

bundle::StreamCipher::~StreamCipher() {
    crypto_wipe(subKey, sizeof(subKey));
}

void bundle::StreamCipher::apply(uint64_t byteOffset, std::span<uint8_t> data) const {
    uint8_t* at = data.data();
    size_t left = data.size();
    uint64_t block = byteOffset / 64;
    const size_t skip = static_cast<size_t>(byteOffset % 64);
    if (skip != 0 && left > 0) {
        // a start inside a block: that block's key stream, from its byte `skip`
        uint8_t stream[64];
        crypto_chacha20_djb(stream, nullptr, sizeof(stream), subKey, nonceTail, block);
        const size_t take = left < 64 - skip ? left : 64 - skip;
        for (size_t i = 0; i < take; i++) {
            at[i] ^= stream[skip + i];
        }
        crypto_wipe(stream, sizeof(stream));
        at += take;
        left -= take;
        block++;
    }
    if (left > 0) {
        crypto_chacha20_djb(at, at, left, subKey, nonceTail, block);
    }
}

bundle::CipherKey bundle::deriveKey(const bundle::CipherKey& key, std::string_view label, std::span<const uint8_t> data) {
    bundle::CipherKey out;
    bundleDerive(out.data(), out.size(), bundleDeriveKindKey, key, label, data);
    return out;
}

bundle::CipherNonce bundle::deriveNonce(const bundle::CipherKey& key, std::string_view label, std::span<const uint8_t> data) {
    bundle::CipherNonce out;
    bundleDerive(out.data(), out.size(), bundleDeriveKindNonce, key, label, data);
    return out;
}

void bundle::wipe(std::span<uint8_t> secret) {
    crypto_wipe(secret.data(), secret.size());
}

#endif  // JASPERENGINE_BUNDLES_ENABLED
