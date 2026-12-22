// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The editor's half of the content key vault (engine/core/bundle/ContentKeyVault.h, which holds the
// format and the derivations both halves use; docs/specs/content-bundles.md R59, R61): what a
// protected build carries so its player can rebuild the project's content keys.
//
//  - A prebuilt build's key block: each entry's three shares, transformed (Basic).
//  - A Compile build's key routine: for each entry, three programs of byte operations on a 32-byte
//    state, chosen at random for the build, each ending at one share; the C++ the editor writes into
//    the game's sources runs them (Generator::contentKeysSource), and runShare() interprets the same
//    operations, so a test checks the arithmetic without a compiler (Stronger).
//
// Both are deterministic: their randomness is derived from the current content key and the build's
// context (the player id, the content pack's stamp and key id), so a build of the same project with
// the same stamp gives the same bytes (R10), and two builds with different stamps (two builds made
// at different times) get different shares and different routines.
//
// Entries: every content key, the current one first, once per allowed certificate on a bound
// Android build (a build bound to none has one entry per key, with 32 zero bytes as its certificate).

#include "bundle/BundleKeys.h"
#include "bundle/ContentKeyVault.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor::vaultwriter {

    // A prebuilt build's key block (ContentKeyVault.h's layout); `certificates` empty: not bound
    std::vector<uint8_t> encodeKeyBlock(const jasperengine::bundle::VaultContext& context, const std::vector<BundleContentKey>& keys,
                                        const std::vector<jasperengine::bundle::CertificateDigest>& certificates);

    struct RoutineOp {
        enum class Kind : uint8_t {
            XorValue,       // s[target] ^= value
            AddValue,       // s[target] += value
            Rotate,         // s[target] rotated left by value (1 to 7) bits
            XorFrom,        // s[target] ^= s[source]
            AddFrom,        // s[target] += s[source]
            SubFrom         // s[target] -= s[source]
        };
        Kind kind = Kind::XorValue;
        uint8_t target = 0;
        uint8_t source = 0;
        uint8_t value = 0;
    };

    struct RoutineShare {
        std::array<uint8_t, 32> start{};
        std::vector<RoutineOp> ops;
    };

    struct RoutineEntry {
        jasperengine::bundle::PackKeyId keyId{};
        std::array<RoutineShare, 3> shares;
    };

    struct KeyRoutine {
        bool bound = false;
        std::vector<RoutineEntry> entries;
    };

    // A Compile build's routine; `certificates` empty: not bound
    KeyRoutine generateKeyRoutine(const jasperengine::bundle::VaultContext& context, const std::vector<BundleContentKey>& keys,
                                  const std::vector<jasperengine::bundle::CertificateDigest>& certificates);
    // what a share's program computes
    std::array<uint8_t, 32> runShare(const RoutineShare& share);
    // S1 ^ S2 ^ S3 of an entry: what the generated C++ writes for it
    std::array<uint8_t, 32> runEntry(const RoutineEntry& entry);
    // the game's content_keys.cpp: the routine and the registrar that hands it to the vault
    std::string keyRoutineSource(const KeyRoutine& routine);

}
