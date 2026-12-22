// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSigning.h"

#include "monocypher.h"
#include "monocypher-ed25519.h"

#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <sys/random.h>
#include <unistd.h>
#elif defined(__ANDROID__)
#include <cstdlib>
#else
#include <unistd.h>
#endif

using namespace jasperengine;

namespace {

    // Monocypher's secret key is the seed followed by its public key; it wipes the seed it is
    // handed, so it gets a copy
    void bundleSigningSecretKey(const bundle::Ed25519Seed& seed, uint8_t secretKey[64], uint8_t publicKey[32]) {
        uint8_t seedCopy[32];
        std::memcpy(seedCopy, seed.data(), sizeof(seedCopy));
        crypto_ed25519_key_pair(secretKey, publicKey, seedCopy);
    }

}

bundle::Ed25519PublicKey bundle::ed25519PublicKey(const bundle::Ed25519Seed& seed) {
    uint8_t secretKey[64];
    bundle::Ed25519PublicKey publicKey;
    bundleSigningSecretKey(seed, secretKey, publicKey.data());
    crypto_wipe(secretKey, sizeof(secretKey));
    return publicKey;
}

bundle::Ed25519Signature bundle::ed25519Sign(const bundle::Ed25519Seed& seed, std::span<const uint8_t> message) {
    uint8_t secretKey[64];
    uint8_t publicKey[32];
    bundleSigningSecretKey(seed, secretKey, publicKey);
    bundle::Ed25519Signature signature;
    crypto_ed25519_sign(signature.data(), secretKey, message.data(), message.size());
    crypto_wipe(secretKey, sizeof(secretKey));
    return signature;
}

bool bundle::randomBytes(std::span<uint8_t> out) {
    uint8_t* at = out.data();
    size_t left = out.size();
    while (left > 0) {
#if defined(_WIN32)
        // (ULONG: a request over 4 GiB goes in pieces)
        const ULONG take = left > 0x10000000u ? 0x10000000u : static_cast<ULONG>(left);
        if (BCryptGenRandom(nullptr, at, take, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
            return false;
        }
#elif defined(__ANDROID__)
        // bionic's getentropy is API 28 and later (the players start at 21); arc4random_buf, which
        // reads the kernel's generator, is in every version and cannot fail
        const size_t take = left;
        arc4random_buf(at, take);
#else
        // getentropy gives at most 256 bytes a call
        const size_t take = left > 256 ? 256 : left;
        if (getentropy(at, take) != 0) {
            return false;
        }
#endif
        at += take;
        left -= take;
    }
    return true;
}
