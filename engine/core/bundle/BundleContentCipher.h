// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// A bundle's own key (docs/specs/content-bundles.md R51, R52, R54): what the game's server hands
// over, how a pack names the key that opens it, and the pack cipher built on it. The export of a
// bundle with Key: Own follows this to the byte:
//
//   key text   64 hex digits (either case): the 32 bytes K of the key file beside the bundle
//   key id     the envelope's: the first 16 bytes of deriveKey(K, "jasperengine.bundle.key-id", {})
//   cipher     XChaCha20 (StreamCipher) under K itself, with each entry's nonce from the index
//   nonces     deriveNonce(K, "jasperengine.bundle.entry", path bytes then the SHA-256 of the
//              entry's plain bytes); the index's with an empty path (BundlePack's PackNonceSource)
//
// Nothing here keeps a key past the cipher object that holds it, which wipes it when it goes.

#include "Export.h"
#include "BundleCrypto.h"
#include "BundlePack.h"

#include <memory>
#include <span>
#include <string_view>

namespace jasperengine::bundle {

    // false when `text` is not 64 hex digits (spaces around it allowed)
    JASPERENGINE_API bool parseOwnKey(std::string_view text, CipherKey& out);
    JASPERENGINE_API PackKeyId ownKeyId(const CipherKey& key);
    // the pack cipher of a key (an own key, or a project content key once it exists)
    JASPERENGINE_API std::shared_ptr<const PackCipher> makeContentCipher(const CipherKey& key);
    // the writer's nonce (PackNonceSource) for a pack under `key`
    JASPERENGINE_API PackNonce contentNonce(const CipherKey& key, std::string_view path, std::span<const uint8_t, 32> sha256OfPlainBytes);

}
