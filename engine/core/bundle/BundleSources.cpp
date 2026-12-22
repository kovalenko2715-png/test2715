// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleSources.h"

#include "BundleContentCipher.h"
#include "util/Sha256.h"

#include "json.hpp"

#include <algorithm>
#include <system_error>

namespace jasperengine::bundle {

namespace {

    int sourcesHexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool sourcesParseHex(const std::string& text, uint8_t* out, size_t size) {
        if (text.size() != size * 2) return false;
        for (size_t i = 0; i < size; i++) {
            const int high = sourcesHexDigit(text[i * 2]);
            const int low = sourcesHexDigit(text[i * 2 + 1]);
            if (high < 0 || low < 0) return false;
            out[i] = static_cast<uint8_t>(high * 16 + low);
        }
        return true;
    }

    std::string sourcesHex(const uint8_t* bytes, size_t size) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        out.reserve(size * 2);
        for (size_t i = 0; i < size; i++) {
            out += digits[bytes[i] >> 4];
            out += digits[bytes[i] & 15];
        }
        return out;
    }

    std::string sourcesWho(const BundleFileCheck& file) {
        return "bundle file " + file.fileName;
    }

    void sourcesFail(BundleFileCheck& file, const char* status, const std::string& reason) {
        file.status = status;
        file.reason = reason;
        file.manifest.reset();
    }

    // R9, R28: the manifest of an opened (and unlocked) pack, which must be the pack's own: the
    // envelope's name, build, platform and shader language, and every file it lists held with
    // the signed hash it lists
    void sourcesReadManifest(BundleFileCheck& file) {
        std::vector<uint8_t> bytes;
        std::string error;
        if (!file.pack->read("bundle.json", bytes, &error)) {
            sourcesFail(file, kCorrupt, sourcesWho(file) + " has no readable bundle.json (" + error + "): download it again");
            return;
        }
        auto manifest = std::make_shared<BundleManifest>();
        const ManifestRead read = BundleManifest::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), *manifest, error);
        if (read == ManifestRead::NewerSchema) {
            sourcesFail(file, kNeedsAppUpdate, sourcesWho(file) + ": " + error + ": update the app");
            return;
        }
        if (read != ManifestRead::Ok) {
            sourcesFail(file, kCorrupt, sourcesWho(file) + ": " + error);
            return;
        }
        const PackEnvelope& envelope = file.envelope;
        if (manifest->name != envelope.name || manifest->buildStamp != envelope.buildStamp || manifest->platform != envelope.platform ||
            manifest->shaderLanguage != envelope.shaderLanguage) {
            sourcesFail(file, kCorrupt, sourcesWho(file) + ": its manifest (bundle '" + manifest->name + "', build " +
                                            std::to_string(manifest->buildStamp) + ") is not the one its envelope names (bundle '" + envelope.name +
                                            "', build " + std::to_string(envelope.buildStamp) + "): export it again");
            return;
        }
        for (const auto& [key, listed] : manifest->files) {
            const PackEntry* entry = file.pack->find(key);
            if (!entry || entry->unpackedSize != listed.size || Sha256::toHex(entry->sha256) != listed.sha256) {
                sourcesFail(file, kCorrupt, sourcesWho(file) + ": its manifest lists " + key + (entry ? " with another hash or size than the pack holds" : ", which the pack does not hold") +
                                                ": export it again");
                return;
            }
        }
        file.manifest = std::move(manifest);
        file.status.clear();
        file.reason.clear();
    }

}

std::string BundleFileCheck::name() const {
    if (manifest) return manifest->name;
    if (envelopeRead && !envelope.name.empty()) return envelope.name;
    return fileName;
}

uint64_t BundleFileCheck::stamp() const {
    if (manifest) return manifest->buildStamp;
    return envelopeRead ? envelope.buildStamp : 0;
}

bool readEmbeddedBundles(const ContentTextReader& read, EmbeddedBundles& out, std::vector<std::string>& problems) {
    out = EmbeddedBundles();
    std::string text;
    if (!read("bundles/index.json", text)) return false;
    const nlohmann::json index = nlohmann::json::parse(text, nullptr, false);
    if (index.is_discarded() || !index.is_object()) {
        problems.push_back("bundles/index.json is not JSON: build the game again");
        return true;
    }
    if (index.value("schemaVersion", 0) > 1) {
        problems.push_back("bundles/index.json is of a newer editor (schema " + std::to_string(index.value("schemaVersion", 0)) +
                           "): build the game with the editor of this player's version");
        return true;
    }
    out.stamp = index.value("stamp", uint64_t(0));
    const nlohmann::json keys = index.value("publicKeys", nlohmann::json::array());
    for (const nlohmann::json& entry : keys) {
        Ed25519PublicKey key{};
        const std::string hex = entry.is_object() ? entry.value("key", std::string()) : std::string();
        if (!sourcesParseHex(hex, key.data(), key.size())) {
            problems.push_back("bundles/index.json lists a public key that is not 64 hex digits: build the game again");
            continue;
        }
        out.publicKeys.push_back(key);
    }
    const nlohmann::json names = index.value("bundles", nlohmann::json::array());
    for (const nlohmann::json& entry : names) {
        if (!entry.is_string() || !isValidBundleName(entry.get<std::string>())) {
            problems.push_back("bundles/index.json names a bundle that is not a bundle name: build the game again");
            continue;
        }
        const std::string name = entry.get<std::string>();
        std::string manifestText, error;
        auto manifest = std::make_shared<BundleManifest>();
        if (!read("bundles/" + name + ".json", manifestText)) {
            problems.push_back("bundles/" + name + ".json is missing: build the game again");
            continue;
        }
        const ManifestRead parsed = BundleManifest::parse(manifestText, *manifest, error);
        if (parsed != ManifestRead::Ok || manifest->name != name) {
            problems.push_back("bundles/" + name + ".json: " + (error.empty() ? std::string("it names another bundle") : error) + ": build the game again");
            continue;
        }
        out.manifests.push_back(std::move(manifest));
    }
    return true;
}

BundleFileCheck checkBundleFile(const std::filesystem::path& path, const BundleVerifyOptions& options) {
    BundleFileCheck file;
    file.path = path;
    const std::u8string utf8 = path.filename().u8string();
    file.fileName.assign(utf8.begin(), utf8.end());
    std::error_code ec;
    const uintmax_t bytes = std::filesystem::file_size(path, ec);
    file.size = ec ? 0 : static_cast<uint64_t>(bytes);

    auto pack = std::make_shared<BundlePack>();
    std::string error;
    const PackStatus opened = pack->openFile(path, &error);
    if (opened == PackStatus::NeedsAppUpdate) {
        sourcesFail(file, kNeedsAppUpdate, sourcesWho(file) + " is of a newer format (" + error + "): update the app");
        return file;
    }
    if (opened != PackStatus::Ok) {
        sourcesFail(file, kCorrupt, sourcesWho(file) + " is not a bundle this player reads (" + error + "): download it again");
        return file;
    }
    file.envelopeRead = true;
    file.envelope = pack->envelope();
    file.encrypted = pack->isEncrypted();

    // R28: signed by a key of the embedded content, checked before anything else is read
    if (const PackSignature* signature = pack->signature()) {
        const Ed25519PublicKey* signer = nullptr;
        for (const Ed25519PublicKey& key : options.publicKeys) {
            const KeyId id = keyId(key);
            if (std::equal(id.begin(), id.end(), signature->keyId.begin())) signer = &key;
        }
        if (!signer) {
            sourcesFail(file, kBadSignature, sourcesWho(file) + " is signed by key " + sourcesHex(signature->keyId.data(), signature->keyId.size()) +
                                                 ", which this game does not list: export it with a signing key of this build (Build Settings > Bundles)");
            return file;
        }
        Ed25519Signature bytesOfSignature;
        std::copy(signature->signature.begin(), signature->signature.end(), bytesOfSignature.begin());
        const Sha256::Digest& digest = pack->signedDigest();
        if (!ed25519Verify(*signer, std::span<const uint8_t>(digest.data(), digest.size()), bytesOfSignature)) {
            sourcesFail(file, kBadSignature, sourcesWho(file) + " does not match its signature: it changed after the export; download it again");
            return file;
        }
    } else if (!options.allowUnsigned) {
        sourcesFail(file, kBadSignature, sourcesWho(file) + " is not signed: export it with the project's signing key (a Development Build "
                                                            "started with --allow-unsigned-bundles mounts unsigned files)");
        return file;
    }
    file.pack = pack;

    // R52, R53, R54: a project key opens it, else it has a key of its own
    if (file.encrypted) {
        std::shared_ptr<const PackCipher> cipher = options.projectCipher ? options.projectCipher(file.envelope.keyId) : nullptr;
        if (cipher) {
            if (pack->unlock(cipher, &error) != PackStatus::Ok) {
                sourcesFail(file, kBadKey, sourcesWho(file) + ": the project's content key does not open it (" + error + "): export it again");
                return file;
            }
        } else {
            file.ownKey = true;
            if (!options.ownKey) {
                sourcesFail(file, kLocked, "bundle '" + file.envelope.name + "' (" + file.fileName + ") has a key of its own: give it with Bundles.unlock('" +
                                               file.envelope.name + "', key)");
                return file;
            }
            unlockBundleFile(file, *options.ownKey);
            return file;
        }
    }
    sourcesReadManifest(file);
    return file;
}

bool unlockBundleFile(BundleFileCheck& file, const CipherKey& key) {
    if (!file.pack || !file.envelopeRead) return false;
    if (!file.pack->isLocked()) {
        if (!file.manifest) sourcesReadManifest(file);
        return file.ok();
    }
    if (ownKeyId(key) != file.envelope.keyId) {
        sourcesFail(file, kBadKey, "the key given is not the key of bundle '" + file.envelope.name + "' (" + file.fileName +
                                       "): give the key exported beside this build of it");
        return false;
    }
    std::string error;
    if (file.pack->unlock(makeContentCipher(key), &error) != PackStatus::Ok) {
        sourcesFail(file, kBadKey, "the key given does not open bundle '" + file.envelope.name + "' (" + file.fileName + "): " + error);
        return false;
    }
    sourcesReadManifest(file);
    return file.ok();
}

std::vector<std::filesystem::path> listBundleFiles(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code typeError;
        if (it->path().extension() == ".jbundle" && it->is_regular_file(typeError)) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
