// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// Where a player's bundles come from (docs/specs/content-bundles.md R11, R15, R27, R28, R46, R52,
// R54): the embedded ones a build lists in bundles/index.json, with the public keys it trusts, and
// the files of data://bundles/, each checked here before anything of it is used: its envelope,
// its signature against the embedded keys (at every start: nothing is cached), its key when it is
// encrypted, then its manifest, which must describe the pack it is in.

#include "Export.h"
#include "BundleCrypto.h"
#include "BundleManifest.h"
#include "BundlePack.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace jasperengine::bundle {

    // R42's codes of what is wrong with a file before the table looks at it
    inline constexpr const char* kLocked = "locked";
    inline constexpr const char* kBadSignature = "bad_signature";
    inline constexpr const char* kBadKey = "bad_key";
    inline constexpr const char* kCorrupt = "corrupt";
    inline constexpr const char* kNeedsAppUpdate = "needs_app_update";

    // bundles/index.json of a player build (editor/bundle/BundleExport embeddedIndex): the bundles
    // it embeds (bundles/<name>.json each) and every public key of the project
    struct EmbeddedBundles {
        uint64_t stamp = 0;
        std::vector<Ed25519PublicKey> publicKeys;
        std::vector<std::shared_ptr<const BundleManifest>> manifests;
    };

    // reads a file of the content (content://-relative), false when there is none
    using ContentTextReader = std::function<bool(const std::string& relative, std::string& text)>;

    // R11: the index and every manifest it names. False when the content has no index (a game
    // without bundles); a malformed part is left out and named in `problems`. Embedded content is
    // trusted: the app's own packaging vouches for it (R28)
    JASPERENGINE_API bool readEmbeddedBundles(const ContentTextReader& read, EmbeddedBundles& out, std::vector<std::string>& problems);

    struct BundleVerifyOptions {
        std::vector<Ed25519PublicKey> publicKeys;
        // a Development Build started with --allow-unsigned-bundles; a release player never
        bool allowUnsigned = false;
        // the project content key that opens packs labelled with an id (R53); null or a null result:
        // none, so an encrypted file is one with a key of its own
        std::function<std::shared_ptr<const PackCipher>(const PackKeyId& id)> projectCipher;
        // a key of its own the game gave (R54)
        std::optional<CipherKey> ownKey;
    };

    // One file of data://bundles/ as far as it could be read
    struct BundleFileCheck {
        std::filesystem::path path;
        std::string fileName;
        uint64_t size = 0;
        bool envelopeRead = false;
        PackEnvelope envelope;
        bool encrypted = false;
        bool ownKey = false;                               // encrypted under a key no project key is
        std::shared_ptr<BundlePack> pack;                  // open (null when it could not be opened)
        std::shared_ptr<const BundleManifest> manifest;    // read and checked (null otherwise)
        std::string status;                                // "" usable, else one of the codes above
        std::string reason;                                // names the file and the fix

        bool ok() const { return status.empty(); }
        // the bundle's name: the manifest's, else the envelope's, else the file's
        // (exported one by one: the editor's Play calls them across the engine library on Windows)
        JASPERENGINE_API std::string name() const;
        JASPERENGINE_API uint64_t stamp() const;
    };

    // Opens and checks one file (any thread: it touches nothing shared)
    JASPERENGINE_API BundleFileCheck checkBundleFile(const std::filesystem::path& path, const BundleVerifyOptions& options);
    // A locked file opened with a key of its own: true when it opened and its manifest checked out;
    // else `file` says bad_key (or corrupt)
    JASPERENGINE_API bool unlockBundleFile(BundleFileCheck& file, const CipherKey& key);

    // the *.jbundle files of a folder, sorted (an absent folder has none)
    JASPERENGINE_API std::vector<std::filesystem::path> listBundleFiles(const std::filesystem::path& folder);

}
