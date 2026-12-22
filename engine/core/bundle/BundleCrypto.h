// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The cryptography every player has for content bundles (docs/specs/content-bundles.md): Ed25519
// verification of a bundle's signature (R27, R28), the XChaCha20 content cipher with random access
// (R51) and the deterministic derivations of its keys and nonces (R51, R10). Signing and key
// creation are the editor's (BundleSigning.h), so no player carries them. Over Monocypher
// (engine/libs/monocypher). Nothing here allocates or has static state.

#include "Export.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace jasperengine::bundle {

    using Ed25519PublicKey = std::array<uint8_t, 32>;
    // the 32-byte private seed of RFC 8032 (the secret part of a signing key)
    using Ed25519Seed = std::array<uint8_t, 32>;
    using Ed25519Signature = std::array<uint8_t, 64>;
    // the first 8 bytes of the SHA-256 of a public key: names the key in a bundle's envelope
    using KeyId = std::array<uint8_t, 8>;
    using CipherKey = std::array<uint8_t, 32>;
    using CipherNonce = std::array<uint8_t, 24>;

    // true when signature is publicKey's Ed25519 signature (RFC 8032, no context, not pre-hashed)
    // of message; a malformed key or a non-canonical signature is false
    JASPERENGINE_API bool ed25519Verify(const Ed25519PublicKey& publicKey, std::span<const uint8_t> message,
                                        const Ed25519Signature& signature);

    JASPERENGINE_API KeyId keyId(const Ed25519PublicKey& publicKey);

    // XChaCha20 (a 256-bit key, a 24-byte nonce, a 64-bit block counter from 0). Encrypting and
    // decrypting are one operation, so a file read in ranges (a video, a streamed sound) is
    // decrypted from any position. Holds only the derived subkey, wiped when destroyed.
    class JASPERENGINE_API StreamCipher {
    public:
        StreamCipher(const CipherKey& key, const CipherNonce& nonce);
        ~StreamCipher();
        StreamCipher(const StreamCipher&) = default;
        StreamCipher& operator=(const StreamCipher&) = default;

        // XORs data, in place, with the key stream's bytes [byteOffset, byteOffset + data.size()):
        // pieces applied at their offsets give the bytes one call over the whole gives
        void apply(uint64_t byteOffset, std::span<uint8_t> data) const;

    private:
        // (plain arrays: a std:: member of an exported class warns on MSVC, C4251)
        uint8_t subKey[32];
        uint8_t nonceTail[8];
    };

    // Keyed BLAKE2b of (a kind byte, label's length, label, data): the same inputs give the same
    // bytes on every platform, and a different label, kind or data gives unrelated ones. The byte
    // layout is part of the bundle format: changing it changes every exported byte.
    JASPERENGINE_API CipherKey deriveKey(const CipherKey& key, std::string_view label, std::span<const uint8_t> data);
    JASPERENGINE_API CipherNonce deriveNonce(const CipherKey& key, std::string_view label, std::span<const uint8_t> data);

    // zeroes memory that held a secret; the compiler cannot drop it as a dead store
    JASPERENGINE_API void wipe(std::span<uint8_t> secret);

}
