// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// The project's bundle signing keys (docs/specs/content-bundles.md R27, R39, R45, R53, D21, D32).
//
// - The public keys are committed with the project: EditorSettings/BundleSigning.yaml, a versioned
//   list (id, public key, created) naming the one that signs, written through AtomicFile with the
//   keys this version does not know kept. Every listed key goes into every player build.
// - The project content keys of Protect Content (R53) are listed there by id only, one of them
//   current (contentKeys: [{id, created}], contentKey: <id>): a protected build carries every listed
//   key, so bundles exported under an older one still open after a rotation, and encrypts with the
//   current one. The id is BundleContentCipher's ownKeyId of the key, in 32 hex digits.
// - The secret key file is one versioned file outside the project: the signing seeds and the
//   content keys (one thing to back up). It is read from JASPER_BUNDLE_SIGNING_KEY, else from the
//   per-user setting (.jasperengine/user/build.yaml), written with owner-only permissions where the
//   OS has them, and never written into the project or a build, nor logged.
//
//   {"format": "jasperengine-bundle-keys", "version": 1,
//    "signing": [{"id": "<16 hex>", "publicKey": "<64 hex>", "seed": "<64 hex>"}, ...],
//    "content": [{"id": "<32 hex>", "key": "<64 hex>", "created": "<ISO 8601>"}, ...]}
//
//   Create Key appends a signing seed, and the first content key when the project has none;
//   Create Content Key appends a content key and makes it current (rotation keeps the older ones).
//   Members a later version adds are kept as they are.

#include "bundle/BundleCrypto.h"
#include "io/AtomicFile.h"
#include "util/YamlValue.h"

#include "yaml-cpp/yaml.h"

#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine::editor {

    struct BundlePublicKey {
        std::string id;                                  // keyId's 16 lowercase hex digits
        jasperengine::bundle::Ed25519PublicKey key{};
        std::string created;                             // ISO 8601, UTC
        YamlValue unknown;                               // its keys this version does not know
    };

    // A content key as the project lists it: its id, never the key
    struct BundleContentKeyId {
        std::string id;                                  // 32 lowercase hex digits
        std::string created;                             // ISO 8601, UTC
        YamlValue unknown;
    };

    // EditorSettings/BundleSigning.yaml
    struct BundleSigningFile {
        static constexpr int FORMAT_VERSION = 1;

        std::vector<BundlePublicKey> keys;
        std::string signing;                             // the id of the key that signs ("" none)
        std::vector<BundleContentKeyId> contentKeys;
        std::string contentKey;                          // the id of the current content key ("" none)
        YamlValue unknown;

        const BundlePublicKey* signingKey() const;
    };

    // What the panel and get_build_info show of a content key (never the key)
    struct BundleContentKeyInfo {
        std::string id;
        std::string created;
        bool current = false;
        bool secretAvailable = false;
    };

    // A content key for one build or export; wiped when it goes
    struct BundleContentKey {
        std::string id;
        jasperengine::bundle::CipherKey key{};

        BundleContentKey() = default;
        BundleContentKey(const BundleContentKey&) = default;
        BundleContentKey& operator=(const BundleContentKey&) = default;
        ~BundleContentKey();
    };

    // Where the secret key file is read from
    struct BundleSecretLocation {
        enum class Source { None, Environment, UserSetting };
        std::filesystem::path path;
        Source source = Source::None;
        // "JASPER_BUNDLE_SIGNING_KEY", "the per-user setting (.jasperengine/user/build.yaml)", "nowhere"
        std::string describe() const;
    };

    // What the panel, get_build_info and `bundle info` show of a key
    struct BundleKeyInfo {
        std::string id;
        std::string fingerprint;
        std::string created;
        bool signing = false;
        bool secretAvailable = false;                    // the secret key file on this computer holds it
    };

    // The signing key, for one export; its seed is wiped when it goes
    struct BundleSigningKey {
        std::string id;
        jasperengine::bundle::Ed25519PublicKey publicKey{};
        jasperengine::bundle::Ed25519Seed seed{};

        BundleSigningKey() = default;
        BundleSigningKey(const BundleSigningKey&) = default;
        BundleSigningKey& operator=(const BundleSigningKey&) = default;
        ~BundleSigningKey();
    };

    namespace bundlekeys {

        inline constexpr const char* ENVIRONMENT = "JASPER_BUNDLE_SIGNING_KEY";
        inline constexpr const char* SECRET_FORMAT = "jasperengine-bundle-keys";
        inline constexpr int SECRET_VERSION = 1;

        // <project>/EditorSettings/BundleSigning.yaml
        std::filesystem::path publicKeysFile(const std::filesystem::path& projectPath);
        // an absent file is an empty list; false with `error` for one this editor cannot use
        bool read(const std::filesystem::path& projectPath, BundleSigningFile& out, std::string& error);
        bool parse(const std::string& text, BundleSigningFile& out, std::string& error);
        std::string encode(const BundleSigningFile& file);
        io::WriteResult write(const std::filesystem::path& projectPath, const BundleSigningFile& file);

        std::string keyIdText(const jasperengine::bundle::Ed25519PublicKey& key);
        // "SHA256:" and the key's SHA-256 in groups of four hex digits
        std::string fingerprint(const jasperengine::bundle::Ed25519PublicKey& key);
        std::string hex(const uint8_t* bytes, size_t size);
        bool parseHex(const std::string& text, uint8_t* out, size_t size);

        // The listed keys with their fingerprints, the signing one marked (an unreadable file: none)
        std::vector<BundleKeyInfo> list(const std::filesystem::path& projectPath);
        // Every listed public key (what a player build embeds)
        std::vector<jasperengine::bundle::Ed25519PublicKey> publicKeys(const std::filesystem::path& projectPath);
        // R7, R34: the project has a signing key, which turns bundles on in a player build
        bool hasSigningKey(const std::filesystem::path& projectPath);

        BundleSecretLocation secretLocation(const std::filesystem::path& projectPath);
        // Create Key's default: the per-user config folder's bundle-keys/<project folder>.jbkey
        std::filesystem::path defaultSecretPath(const std::filesystem::path& projectPath);

        // Create Key: a new seed appended to the secret file (`secretFile`, else where the secret
        // is read from now, else defaultSecretPath), its public key listed and made the signing
        // one; the per-user setting then names the file unless JASPER_BUNDLE_SIGNING_KEY does.
        // Refuses a secret file inside the project.
        // With a signing key listed already this is a rotation: bundles the new key signs open only in
        // games built after it was listed, so `makeSigning` false lists it (every build from now on
        // accepts it) and keeps signing with the old one until an app update has shipped
        bool createKey(const std::filesystem::path& projectPath, const std::filesystem::path& secretFile, BundleKeyInfo& created,
                       std::filesystem::path& writtenTo, std::string& error, bool makeSigning = true);
        // What a rotation means, for the dialog and the CLI to say before it happens (R27)
        extern const char* const ROTATION_WARNING;
        extern const char* const CONTENT_ROTATION_WARNING;
        // Removing a key: games built from now on stop accepting what it signs or encrypts
        extern const char* const REMOVE_WARNING;
        // The signing key for an export: false with an error naming the fix (no key, no secret
        // file set, the file missing or unreadable, or holding no seed of the signing key)
        bool loadSigningKey(const std::filesystem::path& projectPath, BundleSigningKey& out, std::string& error);
        // Remove: later builds no longer list the key (the signing key is refused: create another first)
        bool removePublicKey(const std::filesystem::path& projectPath, const std::string& id, std::string& error);

        // R53: the id of a content key (BundleContentCipher's ownKeyId), 32 hex digits
        std::string contentKeyIdText(const jasperengine::bundle::CipherKey& key);
        // the listed content keys, the current one marked (an unreadable file: none)
        std::vector<BundleContentKeyInfo> contentKeys(const std::filesystem::path& projectPath);
        bool hasContentKey(const std::filesystem::path& projectPath);
        // Rotation: a new content key added to the secret file (where it is read from now, else
        // `secretFile`, else defaultSecretPath), listed and made current; the older ones stay listed
        bool createContentKey(const std::filesystem::path& projectPath, const std::filesystem::path& secretFile, BundleContentKeyInfo& created,
                              std::filesystem::path& writtenTo, std::string& error, bool makeCurrent = true);

        // The ids whose secrets the secret key file on this computer holds (signing and content
        // keys); empty when there is none or it cannot be read
        std::vector<std::string> secretIds(const std::filesystem::path& projectPath);
        // Edits of the public list, on the file as read (the caller writes it, as one undo step):
        // the key that signs (it must be listed and its secret on this computer), the current
        // content key (likewise), and Remove (never the signing or the current one)
        bool chooseSigningKey(BundleSigningFile& file, const std::string& id, const std::vector<std::string>& secrets, std::string& error);
        bool chooseContentKey(BundleSigningFile& file, const std::string& id, const std::vector<std::string>& secrets, std::string& error);
        bool dropKey(BundleSigningFile& file, const std::string& id, std::string& error);
        // Remove: later builds no longer carry the key (the current one is refused: create another first)
        bool removeContentKey(const std::filesystem::path& projectPath, const std::string& id, std::string& error);
        // Every listed content key, the current one first, from the secret file: false with an error
        // naming the fix (no content key, no secret file, a listed key the file lacks)
        bool loadContentKeys(const std::filesystem::path& projectPath, std::vector<BundleContentKey>& out, std::string& error);

    }

}
