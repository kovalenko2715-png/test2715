// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The project content keys inside a protected build (docs/specs/content-bundles.md R53, R59, R61,
// R62): the ContentKeyProvider a protected game installs, which rebuilds a content key each time a
// read needs it and wipes it after (BundleCrypto::wipe). No key, and no share of one, is a string, a
// constant or a file of the build.
//
// What rebuilds a key is an entry: three 32-byte shares S1, S2, S3, with
//
//     key = S1 ^ S2 ^ S3 ^ mask,   mask = deriveKey(0, "jasperengine.vault.mask", context | certificate)
//
// where the context is spread over the build (the player's runtime id, the content pack's build stamp
// and the id of the key that opens it, from its clear envelope) and the certificate is, on a bound
// Android build, the SHA-256 of the certificate Android verified the installed APK with (R61; 32 zero
// bytes on every other build). The shares come from:
//
//  - a prebuilt player (Basic): the key block the editor writes into the content pack's clear block
//    (BundlePack::clearBlock). It stores each share transformed, T = S ^ deriveKey(0,
//    "jasperengine.vault.share", context | entry | share), so no block holds a key or a share as
//    bytes, and one byte changed gives another key. The player's routine is the same in every game:
//    it stops tools that do not know the engine; someone who reads the engine's source can rebuild
//    the key from the build's files.
//
//        "JKVB", u8 version (1), u8 flags (bit 0: bound to certificates), u16 entry count, then per
//        entry: u8[16] the id of the key it rebuilds (BundleContentCipher's ownKeyId), u8[3][32] T1..T3
//
//  - a Compile build (Stronger): a routine the editor generates for that build alone (editor/bundle/
//    ContentKeyRoutine.h, written by editor/Generator into the game's sources), which computes
//    S1 ^ S2 ^ S3 of each entry through a sequence of operations chosen at random for the build. It
//    registers itself before main (setCompiledKeyRoutine); the block is then not read.
//
// A bound build has one entry per content key and allowed certificate: each is tried, and the one
// whose rebuilt key has the id it claims is the key. A wrong certificate gives a wrong key, so there
// is no comparison whose removal would open the content: the pack's index does not decrypt.
//
// A Development Build is never protected (R62): its content is never a protected pack.

#include "Export.h"
#include "BundleCrypto.h"
#include "ContentKeyRoutine.h"
#include "BundlePack.h"
#include "BundleRuntime.h"
#include "io/ResourcePack.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jasperengine::bundle {

    using CertificateDigest = std::array<uint8_t, 32>;

    // What a protected build mixes into every key it rebuilds
    struct VaultContext {
        std::string playerId;           // player::runtimePlayerId(): "" in a Compile build
        uint64_t stamp = 0;             // the content pack's envelope
        PackKeyId packKeyId{};          // the id of the key that opens the content pack
    };

    struct KeyBlockLayout {
        static constexpr char MAGIC[4] = {'J', 'K', 'V', 'B'};
        static constexpr uint8_t VERSION = 1;
        static constexpr uint8_t FLAG_BOUND = 1;
        static constexpr size_t HEADER_BYTES = 8;
        static constexpr size_t ENTRY_BYTES = 16 + 3 * 32;
    };

    // The derivations the editor's writer (editor/bundle/ContentKeyBlock) and the vault share
    JASPERENGINE_API std::vector<uint8_t> vaultContextBytes(const VaultContext& context);
    JASPERENGINE_API CipherKey vaultMask(const VaultContext& context, const CertificateDigest& certificate);
    JASPERENGINE_API CipherKey vaultShareStream(const VaultContext& context, uint32_t entry, uint32_t share);


    class JASPERENGINE_API ContentKeyVault final : public ContentKeyProvider {
    public:
        ContentKeyVault();
        ~ContentKeyVault() override;
        ContentKeyVault(const ContentKeyVault&) = delete;
        ContentKeyVault& operator=(const ContentKeyVault&) = delete;

        // The context and the key block of the content pack (a Compile build's registered routine
        // instead, when there is one), and the certificate a bound block rebuilds keys with. False
        // with the reason when the block is malformed (or absent without a routine).
        bool load(const VaultContext& context, std::span<const uint8_t> block, const CertificateDigest& certificate, std::string& error);
        // tests: a vault of `block` alone, whatever routine this program registered
        bool loadBlock(const VaultContext& context, std::span<const uint8_t> block, const CertificateDigest& certificate, std::string& error);
        bool loaded() const;
        // the ids of the keys the vault can rebuild, the current one (the first) first
        std::vector<PackKeyId> keyIds() const;

        std::shared_ptr<const PackCipher> projectCipher(const PackKeyId& id) const override;
        std::shared_ptr<const PackCipher> catalogCipher() const override;
        bool seal(std::string_view plain, std::string& sealed, std::string& error) const override;
        bool unseal(std::string_view sealed, std::string& plain) const override;

        // The process's: what a protected game's content pack loaded
        static ContentKeyVault& game();

        struct State;

    private:
        std::shared_ptr<const State> state;
    };

    // The certificate this game is bound to: on Android the SHA-256 of the signing certificate
    // Android verified the installed APK with on this device's API level (ApkSignature.h: read from
    // the APK file itself); 32 zero bytes elsewhere and when it cannot be read
    JASPERENGINE_API CertificateDigest installedCertificate();

    // A protected build's content pack (pack format version 2, encrypted, with the key block),
    // opened from a file (an Android asset too) or from memory the caller keeps alive (the web):
    // the game's vault is loaded from it and installed as the content key provider, and the layer
    // that serves every file of the pack is returned. Null with `error` when it is not such a pack
    // or its key cannot be rebuilt (a re-signed APK, a pack of another player).
    JASPERENGINE_API std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(const std::filesystem::path& path, std::string& error);
    JASPERENGINE_API std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(std::span<const uint8_t> bytes, std::string& error);

}
