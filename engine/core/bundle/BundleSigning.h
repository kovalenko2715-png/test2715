// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Signing and key creation for content bundles (docs/specs/content-bundles.md R27, R53): the
// editor's half of BundleCrypto.h. BundleSigning.cpp is compiled only into the editor's engine
// and the unit tests (engine/CMakeLists.txt), so a player that called these would not link: no
// release binary carries a signing path.

#include "BundleCrypto.h"

namespace jasperengine::bundle {

    // the public key of a private seed (RFC 8032 5.1.5)
    JASPERENGINE_API Ed25519PublicKey ed25519PublicKey(const Ed25519Seed& seed);
    // the Ed25519 signature of message (RFC 8032 5.1.6; deterministic: the same inputs give the
    // same 64 bytes)
    JASPERENGINE_API Ed25519Signature ed25519Sign(const Ed25519Seed& seed, std::span<const uint8_t> message);

    // fills out from the operating system's generator (getentropy, Android's arc4random_buf,
    // BCryptGenRandom); false when it failed, and then out holds nothing to use as a key
    JASPERENGINE_API bool randomBytes(std::span<uint8_t> out);

}
