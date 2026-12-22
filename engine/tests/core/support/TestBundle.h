// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef TESTS_TESTBUNDLE_H
#define TESTS_TESTBUNDLE_H

// Bundle files (pack format version 2, engine/core/bundle/BundlePack.h) written by the layout,
// independent of the editor's writer, with a real Ed25519 signature (BundleSigning, which the test
// binary links), Zstandard entries and a key of their own (BundleContentCipher.h) on request; and
// the embedded side of a player build (bundles/index.json and bundles/<name>.json).

#include "bundle/BundleContentCipher.h"
#include "bundle/BundleCrypto.h"
#include "bundle/BundleManifest.h"
#include "bundle/BundlePack.h"
#include "bundle/BundleSigning.h"
#include "util/Sha256.h"

#include "json.hpp"
#include "zstd.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace testsupport {

    struct TestBundleFile {
        std::string path;                   // the pack key
        std::string bytes;
        bool compress = false;              // stored as one Zstandard frame
    };

    struct TestBundleSpec {
        // name, stamp, platform, shader language and the lists; the files are filled in here
        jasperengine::bundle::BundleManifest manifest;
        std::vector<TestBundleFile> files;
        std::optional<jasperengine::bundle::Ed25519Seed> signer;      // nullopt: unsigned
        std::optional<jasperengine::bundle::CipherKey> ownKey;        // encrypted with a key of its own
        // the manifest's JSON before it is stored (a newer schema, a lie about the name)
        std::function<void(nlohmann::json&)> editManifest;
    };

    struct TestBundle {
        std::vector<uint8_t> bytes;
        std::map<std::string, uint64_t> offsets;   // where each entry's stored bytes start
    };

    inline jasperengine::bundle::Ed25519Seed testSeed(uint8_t value) {
        jasperengine::bundle::Ed25519Seed seed;
        seed.fill(value);
        return seed;
    }

    inline jasperengine::bundle::BundleManifest testManifest(const std::string& name, uint64_t stamp) {
        jasperengine::bundle::BundleManifest manifest;
        manifest.name = name;
        manifest.buildStamp = stamp;
        manifest.version = "1.0";
        manifest.platform = "linux";
        manifest.shaderLanguage = "glsl410";
        manifest.contentMajor = 1;
        manifest.contentMinor = 15;
        return manifest;
    }

    inline TestBundle makeTestBundle(TestBundleSpec spec) {
        using namespace jasperengine::bundle;
        using jasperengine::Sha256;
        auto put16 = [](std::vector<uint8_t>& out, uint64_t v) { for (int i = 0; i < 2; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8))); };
        auto put32 = [](std::vector<uint8_t>& out, uint64_t v) { for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8))); };
        auto put64 = [](std::vector<uint8_t>& out, uint64_t v) { for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8))); };
        auto putText = [&](std::vector<uint8_t>& out, const std::string& text) {
            put16(out, text.size());
            out.insert(out.end(), text.begin(), text.end());
        };
        auto sha = [](const std::vector<uint8_t>& data) {
            Sha256 hasher;
            hasher.update(data.data(), data.size());
            return hasher.finish();
        };
        std::shared_ptr<const PackCipher> cipher = spec.ownKey ? makeContentCipher(*spec.ownKey) : nullptr;

        struct Stored {
            std::string path;
            std::vector<uint8_t> stored;
            uint64_t unpacked = 0;
            bool zstd = false;
            PackNonce nonce{};
            Sha256::Digest sha{};
        };
        auto store = [&](const TestBundleFile& file) {
            Stored out;
            out.path = file.path;
            std::vector<uint8_t> plain(file.bytes.begin(), file.bytes.end());
            out.unpacked = plain.size();
            const Sha256::Digest plainSha = sha(plain);
            out.stored = plain;
            if (file.compress) {
                std::vector<uint8_t> compressed(ZSTD_compressBound(plain.size()));
                compressed.resize(ZSTD_compress(compressed.data(), compressed.size(), plain.data(), plain.size(), 3));
                out.stored = std::move(compressed);
                out.zstd = true;
            }
            if (cipher) {
                out.nonce = contentNonce(*spec.ownKey, file.path, plainSha);
                cipher->apply(out.nonce, 0, out.stored);
            }
            out.sha = sha(out.stored);
            return out;
        };

        std::vector<Stored> entries;
        for (const TestBundleFile& file : spec.files) {
            entries.push_back(store(file));
            const Stored& last = entries.back();
            BundleFile listed;
            listed.storedSize = last.stored.size();
            listed.size = last.unpacked;
            listed.method = last.zstd ? "zstd" : "store";
            listed.sha256 = Sha256::toHex(last.sha);
            spec.manifest.files[file.path] = listed;
        }
        if (spec.ownKey) spec.manifest.key = BundleKey::Own;
        nlohmann::json manifestJson = spec.manifest.toJson();
        if (spec.editManifest) spec.editManifest(manifestJson);
        entries.push_back(store({"bundle.json", manifestJson.dump(2), false}));
        std::sort(entries.begin(), entries.end(), [](const Stored& a, const Stored& b) { return a.path < b.path; });

        std::vector<uint8_t> envelope;
        put64(envelope, spec.manifest.buildStamp);
        PackKeyId envelopeKey{};
        if (spec.ownKey) envelopeKey = ownKeyId(*spec.ownKey);
        envelope.insert(envelope.end(), envelopeKey.begin(), envelopeKey.end());
        putText(envelope, spec.manifest.name);
        putText(envelope, spec.manifest.platform);
        putText(envelope, spec.manifest.shaderLanguage);

        TestBundle out;
        std::vector<uint8_t> plainIndex;
        put32(plainIndex, entries.size());
        uint64_t at = BundlePack::HEADER_BYTES + envelope.size();
        std::vector<uint64_t> offsets;
        for (const Stored& entry : entries) {
            at = (at + 15) / 16 * 16;
            offsets.push_back(at);
            out.offsets[entry.path] = at;
            putText(plainIndex, entry.path);
            put64(plainIndex, at);
            put64(plainIndex, entry.stored.size());
            put64(plainIndex, entry.unpacked);
            plainIndex.push_back(entry.zstd ? 1 : 0);
            plainIndex.insert(plainIndex.end(), entry.nonce.begin(), entry.nonce.end());
            plainIndex.insert(plainIndex.end(), entry.sha.begin(), entry.sha.end());
            at += entry.stored.size();
        }
        const uint64_t indexOffset = (at + 15) / 16 * 16;
        std::vector<uint8_t> storedIndex(BundlePack::INDEX_CHECK, BundlePack::INDEX_CHECK + 8);
        storedIndex.insert(storedIndex.end(), plainIndex.begin(), plainIndex.end());
        PackNonce indexNonce{};
        if (cipher) {
            indexNonce = contentNonce(*spec.ownKey, "", sha(plainIndex));
            cipher->apply(indexNonce, 0, storedIndex);
        }

        std::vector<uint8_t>& bytes = out.bytes;
        bytes.assign(BundlePack::MAGIC, BundlePack::MAGIC + 8);
        put32(bytes, BundlePack::VERSION);
        put32(bytes, (cipher ? BundlePack::FLAG_ENCRYPTED : 0u) | (spec.signer ? BundlePack::FLAG_SIGNED : 0u));
        put32(bytes, envelope.size());
        put32(bytes, 0);
        put64(bytes, indexOffset);
        put64(bytes, storedIndex.size());
        put64(bytes, plainIndex.size());
        bytes.insert(bytes.end(), indexNonce.begin(), indexNonce.end());
        bytes.insert(bytes.end(), envelope.begin(), envelope.end());
        Sha256 digest;
        digest.update(bytes.data(), bytes.size());
        digest.update(storedIndex.data(), storedIndex.size());
        const Sha256::Digest signedDigest = digest.finish();
        for (size_t i = 0; i < entries.size(); i++) {
            bytes.resize(offsets[i], 0);
            bytes.insert(bytes.end(), entries[i].stored.begin(), entries[i].stored.end());
        }
        bytes.resize(indexOffset, 0);
        bytes.insert(bytes.end(), storedIndex.begin(), storedIndex.end());
        if (spec.signer) {
            bytes.insert(bytes.end(), BundlePack::TRAILER_MAGIC, BundlePack::TRAILER_MAGIC + 4);
            put32(bytes, BundlePack::TRAILER_VERSION);
            const KeyId signerId = keyId(ed25519PublicKey(*spec.signer));
            bytes.insert(bytes.end(), signerId.begin(), signerId.end());
            const Ed25519Signature signature = ed25519Sign(*spec.signer, std::span<const uint8_t>(signedDigest.data(), signedDigest.size()));
            bytes.insert(bytes.end(), signature.begin(), signature.end());
        }
        return out;
    }

    inline bool writeTestFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        FILE* file = std::fopen(path.string().c_str(), "wb");
        if (!file) return false;
        const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
        return std::fclose(file) == 0 && written;
    }

    // a player build's embedded side: bundles/index.json and each manifest, listing `files` (the
    // build's copies, stored as they are) as the manifest's of each bundle
    struct TestEmbedded {
        std::vector<jasperengine::bundle::BundleManifest> manifests;
        std::vector<std::vector<std::string>> heldPaths;     // per manifest: the build's files it holds
    };

    inline std::vector<std::pair<std::string, std::string>> embeddedContent(TestEmbedded embedded, const std::map<std::string, std::string>& build,
                                                                            const std::vector<jasperengine::bundle::Ed25519PublicKey>& publicKeys,
                                                                            uint64_t stamp) {
        std::map<std::string, std::string> files = build;
        nlohmann::json keys = nlohmann::json::array();
        auto hex = [](const uint8_t* data, size_t size) {
            static const char digits[] = "0123456789abcdef";
            std::string out;
            for (size_t i = 0; i < size; i++) {
                out += digits[data[i] >> 4];
                out += digits[data[i] & 15];
            }
            return out;
        };
        for (const jasperengine::bundle::Ed25519PublicKey& key : publicKeys) {
            const jasperengine::bundle::KeyId id = jasperengine::bundle::keyId(key);
            keys.push_back({{"id", hex(id.data(), id.size())}, {"key", hex(key.data(), key.size())}});
        }
        nlohmann::json names = nlohmann::json::array();
        for (size_t i = 0; i < embedded.manifests.size(); i++) {
            jasperengine::bundle::BundleManifest& manifest = embedded.manifests[i];
            for (const std::string& path : embedded.heldPaths[i]) {
                const std::string& data = build.at(path);
                jasperengine::bundle::BundleFile listed;
                listed.storedSize = data.size();
                listed.size = data.size();
                listed.sha256 = jasperengine::sha256Hex(data);
                manifest.files[path] = listed;
            }
            files["bundles/" + manifest.name + ".json"] = manifest.toJson().dump(2);
            names.push_back(manifest.name);
        }
        files["bundles/index.json"] = nlohmann::json{{"schemaVersion", 1}, {"stamp", stamp}, {"bundles", names}, {"publicKeys", keys}}.dump(2);
        return std::vector<std::pair<std::string, std::string>>(files.begin(), files.end());
    }

}

#endif // TESTS_TESTBUNDLE_H
