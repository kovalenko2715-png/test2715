// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "bundle/BundleKeys.h"

#include "AppSettings.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleSigning.h"
#include "cook/BuildReportHistory.h"
#include "util/FileUtils.h"
#include "util/Sha256.h"

#include "json.hpp"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    const char* const kSigningKnownKeys[] = {"formatVersion", "signing", "keys", "contentKey", "contentKeys"};
    const char* const kSigningKeyKnownKeys[] = {"id", "publicKey", "created"};
    const char* const kContentKeyKnownKeys[] = {"id", "created"};

    bool keysKnown(const std::string& key, const char* const* begin, const char* const* end) {
        return std::any_of(begin, end, [&](const char* known) { return key == known; });
    }

    bool keysReadText(const fs::path& path, std::string& out) {
        std::ifstream in(path, std::ios::binary);
        if (!in) return false;
        std::ostringstream text;
        text << in.rdbuf();
        out = text.str();
        return !in.bad();
    }

    // inside the project's folder (lexically, after both are made absolute)
    bool keysInsideProject(const fs::path& projectPath, const fs::path& file) {
        std::error_code ec;
        const fs::path root = fs::weakly_canonical(fs::absolute(projectPath, ec), ec).lexically_normal();
        const fs::path where = fs::weakly_canonical(fs::absolute(file, ec), ec).lexically_normal();
        const fs::path relative = where.lexically_relative(root);
        return !relative.empty() && *relative.begin() != "..";
    }

    // The secret file's JSON: an object of this format with a "signing" list (the members a later
    // version adds are kept)
    bool keysReadSecret(const fs::path& path, nlohmann::json& out, std::string& error) {
        std::string text;
        if (!keysReadText(path, text)) {
            error = "cannot be read";
            return false;
        }
        nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object() || parsed.value("format", std::string()) != bundlekeys::SECRET_FORMAT) {
            error = "is not a JasperEngine bundle key file";
            return false;
        }
        if (!parsed.contains("version") || !parsed["version"].is_number_integer()) {
            error = "has no version";
            return false;
        }
        if (parsed["version"].get<int>() > bundlekeys::SECRET_VERSION) {
            error = "was written by a newer editor (version " + std::to_string(parsed["version"].get<int>()) + "): update the editor";
            return false;
        }
        if (!parsed.contains("signing")) parsed["signing"] = nlohmann::json::array();
        if (!parsed["signing"].is_array()) {
            error = "is damaged (signing is not a list)";
            return false;
        }
        if (parsed.contains("content") && !parsed["content"].is_array()) {
            error = "is damaged (content is not a list)";
            return false;
        }
        out = std::move(parsed);
        return true;
    }

    // written empty first and made owner-only, then filled: the secret never sits in a file others
    // can read (writeFileAtomic keeps an existing file's permission bits)
    bool keysWriteSecret(const fs::path& path, const std::string& text, std::string& error) {
        std::error_code ec;
        if (!fs::exists(path, ec)) {
            const io::WriteResult created = io::writeFileAtomic(path, std::string_view());
            if (!created.ok()) {
                error = io::describeWriteError(created);
                return false;
            }
        }
        fs::permissions(path, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
        const io::WriteResult written = io::writeFileAtomic(path, text);
        if (!written.ok()) {
            error = io::describeWriteError(written);
            return false;
        }
        return true;
    }

    // a new content key appended to the secret's "content" list; its id, or "" when the system's
    // generator failed
    std::string keysAppendContentKey(nlohmann::json& secret, const std::string& created) {
        bundle::CipherKey key{};
        if (!bundle::randomBytes(std::span<uint8_t>(key.data(), key.size()))) return std::string();
        const std::string id = bundlekeys::contentKeyIdText(key);
        if (!secret.contains("content")) secret["content"] = nlohmann::json::array();
        secret["content"].push_back({{"id", id}, {"key", bundlekeys::hex(key.data(), key.size())}, {"created", created}});
        bundle::wipe(std::span<uint8_t>(key.data(), key.size()));
        return id;
    }

    // the secret file a key goes into: `secretFile`, else where it is read from now, else the default
    fs::path keysSecretTarget(const fs::path& projectPath, const fs::path& secretFile) {
        const BundleSecretLocation location = bundlekeys::secretLocation(projectPath);
        const fs::path target = !secretFile.empty() ? secretFile : !location.path.empty() ? location.path : bundlekeys::defaultSecretPath(projectPath);
        return fs::absolute(target).lexically_normal();
    }

    // the secret's JSON as it is, or a new one; false with the reason
    bool keysOpenSecret(const fs::path& projectPath, const fs::path& target, nlohmann::json& secret, std::string& error) {
        if (keysInsideProject(projectPath, target)) {
            error = "the secret key file " + FileUtils::pathToGenericUtf8(target) +
                    " would be inside the project, where it would be committed and shipped: choose a file outside the project";
            return false;
        }
        secret = {{"format", bundlekeys::SECRET_FORMAT}, {"version", bundlekeys::SECRET_VERSION}, {"signing", nlohmann::json::array()}};
        std::error_code ec;
        if (fs::exists(target, ec)) {
            std::string why;
            if (!keysReadSecret(target, secret, why)) {
                error = "the secret key file " + FileUtils::pathToGenericUtf8(target) + " " + why + ": choose another file";
                return false;
            }
            secret["version"] = std::max(secret["version"].get<int>(), bundlekeys::SECRET_VERSION);
        }
        return true;
    }

    // written, then wiped from memory
    bool keysStoreSecret(nlohmann::json& secret, const fs::path& target, std::string& error) {
        std::string text = secret.dump(2) + "\n";
        secret = nlohmann::json();
        std::string why;
        const bool stored = keysWriteSecret(target, text, why);
        bundle::wipe(std::span<uint8_t>(reinterpret_cast<uint8_t*>(text.data()), text.size()));
        if (!stored) error = "the secret key file could not be written: " + why;
        return stored;
    }

    std::string keysNoKeyFix(const fs::path& projectPath) {
        return "create one in Build Settings > Bundles > Create Key, or run `jasperengine-editor bundle create-key --project " +
               FileUtils::pathToGenericUtf8(projectPath) + "`";
    }

}

BundleSigningKey::~BundleSigningKey() {
    bundle::wipe(std::span<uint8_t>(seed.data(), seed.size()));
}

BundleContentKey::~BundleContentKey() {
    bundle::wipe(std::span<uint8_t>(key.data(), key.size()));
}

const BundlePublicKey* BundleSigningFile::signingKey() const {
    if (signing.empty()) return nullptr;
    for (const BundlePublicKey& key : keys)
        if (key.id == signing) return &key;
    return nullptr;
}

std::string BundleSecretLocation::describe() const {
    switch (source) {
        case Source::Environment: return std::string(bundlekeys::ENVIRONMENT);
        case Source::UserSetting: return "the per-user setting (.jasperengine/user/build.yaml)";
        case Source::None: break;
    }
    return "nowhere";
}

fs::path bundlekeys::publicKeysFile(const fs::path& projectPath) {
    return projectPath / "EditorSettings" / "BundleSigning.yaml";
}

std::string bundlekeys::hex(const uint8_t* bytes, size_t size) {
    static const char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(size * 2);
    for (size_t i = 0; i < size; i++) {
        text += digits[bytes[i] >> 4];
        text += digits[bytes[i] & 15];
    }
    return text;
}

bool bundlekeys::parseHex(const std::string& text, uint8_t* out, size_t size) {
    if (text.size() != size * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < size; i++) {
        const int high = nibble(text[i * 2]);
        const int low = nibble(text[i * 2 + 1]);
        if (high < 0 || low < 0) return false;
        out[i] = static_cast<uint8_t>(high * 16 + low);
    }
    return true;
}

std::string bundlekeys::keyIdText(const bundle::Ed25519PublicKey& key) {
    const bundle::KeyId id = bundle::keyId(key);
    return hex(id.data(), id.size());
}

std::string bundlekeys::fingerprint(const bundle::Ed25519PublicKey& key) {
    Sha256 hash;
    hash.update(key.data(), key.size());
    const std::string digest = Sha256::toHex(hash.finish());
    std::string text = "SHA256:";
    for (size_t i = 0; i < digest.size(); i += 4) text += (i ? ":" : "") + digest.substr(i, 4);
    return text;
}

bool bundlekeys::parse(const std::string& text, BundleSigningFile& out, std::string& error) {
    YAML::Node root;
    try {
        root = YAML::Load(text);
    } catch (const YAML::Exception& e) {
        error = std::string("not YAML: ") + e.what();
        return false;
    }
    if (!root.IsMap()) {
        error = "not a bundle signing file (a YAML map with formatVersion)";
        return false;
    }
    BundleSigningFile file;
    try {
        const YAML::Node version = root["formatVersion"];
        int format = 0;
        if (!version.IsDefined() || !version.IsScalar()) {
            error = "formatVersion is missing";
            return false;
        }
        try {
            format = version.as<int>();
        } catch (const YAML::Exception&) {
            error = "formatVersion must be a number";
            return false;
        }
        if (format > BundleSigningFile::FORMAT_VERSION) {
            error = "made by a newer editor: update to sign with it (formatVersion " + std::to_string(format) + ")";
            return false;
        }
        if (format < 1) {
            error = "formatVersion must be 1";
            return false;
        }
        if (const YAML::Node keys = root["keys"]; keys.IsDefined() && !keys.IsNull()) {
            if (!keys.IsSequence()) {
                error = "keys must be a list of {id, publicKey, created}";
                return false;
            }
            for (const YAML::Node& item : keys) {
                if (!item.IsMap() || !item["publicKey"].IsScalar()) {
                    error = "keys must be a list of {id, publicKey, created}";
                    return false;
                }
                BundlePublicKey key;
                if (!parseHex(item["publicKey"].Scalar(), key.key.data(), key.key.size())) {
                    error = "a public key is not 64 hex digits";
                    return false;
                }
                key.id = keyIdText(key.key);
                if (item["id"].IsScalar() && item["id"].Scalar() != key.id) {
                    error = "key " + item["id"].Scalar() + " does not match its public key (its id is " + key.id + ")";
                    return false;
                }
                if (item["created"].IsScalar()) key.created = item["created"].Scalar();
                key.unknown = YAML::Node(YAML::NodeType::Map);
                for (const auto& entry : item)
                    if (!keysKnown(entry.first.Scalar(), std::begin(kSigningKeyKnownKeys), std::end(kSigningKeyKnownKeys)))
                        key.unknown[entry.first.Scalar()] = YAML::Clone(entry.second);
                file.keys.push_back(std::move(key));
            }
        }
        if (const YAML::Node signing = root["signing"]; signing.IsDefined() && !signing.IsNull()) {
            if (!signing.IsScalar()) {
                error = "signing must be the id of a listed key";
                return false;
            }
            file.signing = signing.Scalar();
            if (!file.signingKey()) {
                error = "signing names key " + file.signing + ", which the file does not list";
                return false;
            }
        }
        if (const YAML::Node content = root["contentKeys"]; content.IsDefined() && !content.IsNull()) {
            if (!content.IsSequence()) {
                error = "contentKeys must be a list of {id, created}";
                return false;
            }
            for (const YAML::Node& item : content) {
                uint8_t probe[16];
                if (!item.IsMap() || !item["id"].IsScalar() || !parseHex(item["id"].Scalar(), probe, sizeof(probe))) {
                    error = "contentKeys must be a list of {id, created}, each id 32 hex digits";
                    return false;
                }
                BundleContentKeyId key;
                key.id = hex(probe, sizeof(probe));
                if (item["created"].IsScalar()) key.created = item["created"].Scalar();
                key.unknown = YAML::Node(YAML::NodeType::Map);
                for (const auto& entry : item)
                    if (!keysKnown(entry.first.Scalar(), std::begin(kContentKeyKnownKeys), std::end(kContentKeyKnownKeys)))
                        key.unknown[entry.first.Scalar()] = YAML::Clone(entry.second);
                file.contentKeys.push_back(std::move(key));
            }
        }
        if (const YAML::Node current = root["contentKey"]; current.IsDefined() && !current.IsNull()) {
            if (!current.IsScalar()) {
                error = "contentKey must be the id of a listed content key";
                return false;
            }
            file.contentKey = current.Scalar();
            const bool listed = std::any_of(file.contentKeys.begin(), file.contentKeys.end(), [&](const BundleContentKeyId& key) { return key.id == file.contentKey; });
            if (!listed) {
                error = "contentKey names " + file.contentKey + ", which contentKeys does not list";
                return false;
            }
        }
        file.unknown = YAML::Node(YAML::NodeType::Map);
        for (const auto& entry : root)
            if (!keysKnown(entry.first.Scalar(), std::begin(kSigningKnownKeys), std::end(kSigningKnownKeys)))
                file.unknown[entry.first.Scalar()] = YAML::Clone(entry.second);
    } catch (const YAML::Exception& e) {
        error = e.what();
        return false;
    }
    out = std::move(file);
    return true;
}

std::string bundlekeys::encode(const BundleSigningFile& file) {
    YAML::Emitter out;
    out << YAML::BeginMap;
    out << YAML::Key << "formatVersion" << YAML::Value << BundleSigningFile::FORMAT_VERSION;
    if (!file.signing.empty()) out << YAML::Key << "signing" << YAML::Value << YAML::DoubleQuoted << file.signing;
    out << YAML::Key << "keys" << YAML::Value << YAML::BeginSeq;
    for (const BundlePublicKey& key : file.keys) {
        out << YAML::BeginMap;
        out << YAML::Key << "id" << YAML::Value << YAML::DoubleQuoted << key.id;
        out << YAML::Key << "publicKey" << YAML::Value << hex(key.key.data(), key.key.size());
        if (!key.created.empty()) out << YAML::Key << "created" << YAML::Value << YAML::DoubleQuoted << key.created;
        if (key.unknown.IsMap())
            for (const auto& entry : key.unknown) out << YAML::Key << entry.first << YAML::Value << entry.second;
        out << YAML::EndMap;
    }
    out << YAML::EndSeq;
    if (!file.contentKey.empty()) out << YAML::Key << "contentKey" << YAML::Value << YAML::DoubleQuoted << file.contentKey;
    if (!file.contentKeys.empty()) {
        out << YAML::Key << "contentKeys" << YAML::Value << YAML::BeginSeq;
        for (const BundleContentKeyId& key : file.contentKeys) {
            out << YAML::BeginMap;
            out << YAML::Key << "id" << YAML::Value << YAML::DoubleQuoted << key.id;
            if (!key.created.empty()) out << YAML::Key << "created" << YAML::Value << YAML::DoubleQuoted << key.created;
            if (key.unknown.IsMap())
                for (const auto& entry : key.unknown) out << YAML::Key << entry.first << YAML::Value << entry.second;
            out << YAML::EndMap;
        }
        out << YAML::EndSeq;
    }
    if (file.unknown.IsMap())
        for (const auto& entry : file.unknown) out << YAML::Key << entry.first << YAML::Value << entry.second;
    out << YAML::EndMap;
    return std::string(out.c_str()) + "\n";
}

bool bundlekeys::read(const fs::path& projectPath, BundleSigningFile& out, std::string& error) {
    const fs::path file = publicKeysFile(projectPath);
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        out = BundleSigningFile();
        return true;
    }
    std::string text;
    if (!keysReadText(file, text)) {
        error = "EditorSettings/BundleSigning.yaml cannot be read";
        return false;
    }
    if (!parse(text, out, error)) {
        error = "EditorSettings/BundleSigning.yaml: " + error;
        return false;
    }
    return true;
}

io::WriteResult bundlekeys::write(const fs::path& projectPath, const BundleSigningFile& file) {
    return io::writeFileAtomic(publicKeysFile(projectPath), encode(file));
}

std::vector<BundleKeyInfo> bundlekeys::list(const fs::path& projectPath) {
    std::vector<BundleKeyInfo> out;
    BundleSigningFile file;
    std::string error;
    if (!read(projectPath, file, error)) return out;
    const std::vector<std::string> secrets = secretIds(projectPath);
    for (const BundlePublicKey& key : file.keys)
        out.push_back({key.id, fingerprint(key.key), key.created, key.id == file.signing,
                       std::find(secrets.begin(), secrets.end(), key.id) != secrets.end()});
    return out;
}

std::vector<bundle::Ed25519PublicKey> bundlekeys::publicKeys(const fs::path& projectPath) {
    std::vector<bundle::Ed25519PublicKey> out;
    BundleSigningFile file;
    std::string error;
    if (!read(projectPath, file, error)) return out;
    for (const BundlePublicKey& key : file.keys) out.push_back(key.key);
    return out;
}

bool bundlekeys::hasSigningKey(const fs::path& projectPath) {
    std::error_code ec;
    if (!fs::exists(publicKeysFile(projectPath), ec)) return false;
    BundleSigningFile file;
    std::string error;
    return read(projectPath, file, error) && file.signingKey() != nullptr;
}

BundleSecretLocation bundlekeys::secretLocation(const fs::path& projectPath) {
    BundleSecretLocation location;
    const char* environment = std::getenv(ENVIRONMENT);
    if (environment && *environment) {
        location.path = FileUtils::pathFromUtf8(environment);
        location.source = BundleSecretLocation::Source::Environment;
        return location;
    }
    const fs::path setting = AppSettings::getBundleSigningKeyPath(projectPath);
    if (!setting.empty()) {
        location.path = setting;
        location.source = BundleSecretLocation::Source::UserSetting;
    }
    return location;
}

fs::path bundlekeys::defaultSecretPath(const fs::path& projectPath) {
    std::string name = FileUtils::pathToUtf8(fs::absolute(projectPath).lexically_normal().filename());
    if (name.empty()) name = "project";
    return AppSettings::getUserConfigDirectory() / "bundle-keys" / FileUtils::pathFromUtf8(name + ".jbkey");
}

const char* const bundlekeys::ROTATION_WARNING =
    "Bundles signed with a new key open only in games built after it was listed: every game already installed accepts only the keys "
    "it was built with, and refuses them (bad_signature). Create it without signing with it, build and ship an app update, keep "
    "signing with the old key until players have that update, then switch the Signing Key.";
const char* const bundlekeys::CONTENT_ROTATION_WARNING =
    "Bundles and catalogs encrypted with a new content key open only in games built after it was listed: games already installed "
    "cannot decrypt them. Create it without making it current, build and ship an app update, then make it current.";
const char* const bundlekeys::REMOVE_WARNING =
    "Games built from now on stop accepting what this key signs or encrypts; games already installed keep it.";

bool bundlekeys::createKey(const fs::path& projectPath, const fs::path& secretFile, BundleKeyInfo& created, fs::path& writtenTo,
                           std::string& error, bool makeSigning) {
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    const BundleSecretLocation location = secretLocation(projectPath);
    const fs::path target = keysSecretTarget(projectPath, secretFile);
    nlohmann::json secret;
    if (!keysOpenSecret(projectPath, target, secret, error)) return false;

    bundle::Ed25519Seed seed{};
    if (!bundle::randomBytes(std::span<uint8_t>(seed.data(), seed.size()))) {
        error = "the operating system's random generator failed: no key was created";
        return false;
    }
    const bundle::Ed25519PublicKey publicKey = bundle::ed25519PublicKey(seed);
    const std::string id = keyIdText(publicKey);
    secret["signing"].push_back({{"id", id}, {"publicKey", hex(publicKey.data(), publicKey.size())}, {"seed", hex(seed.data(), seed.size())}});
    bundle::wipe(std::span<uint8_t>(seed.data(), seed.size()));
    const std::string when = BuildReportHistory::isoTime(std::time(nullptr));
    // R53: the first content key comes with the first signing key (one file to back up)
    std::string contentId;
    if (file.contentKeys.empty()) {
        contentId = keysAppendContentKey(secret, when);
        if (contentId.empty()) {
            error = "the operating system's random generator failed: no key was created";
            return false;
        }
    }
    if (!keysStoreSecret(secret, target, error)) return false;

    BundlePublicKey key;
    key.id = id;
    key.key = publicKey;
    key.created = when;
    key.unknown = YAML::Node(YAML::NodeType::Map);
    file.keys.push_back(key);
    // the first key always signs: there is no other
    const bool signs = makeSigning || file.signing.empty();
    if (signs) file.signing = id;
    if (!contentId.empty()) {
        file.contentKeys.push_back({contentId, when, YAML::Node(YAML::NodeType::Map)});
        file.contentKey = contentId;
    }
    const io::WriteResult written = write(projectPath, file);
    if (!written.ok()) {
        error = "EditorSettings/BundleSigning.yaml: " + io::describeWriteError(written) + " (the secret key was added to " +
                FileUtils::pathToGenericUtf8(target) + ")";
        return false;
    }
    // the next export finds it there, unless the environment names the file
    if (location.source != BundleSecretLocation::Source::Environment && !AppSettings::setBundleSigningKeyPath(projectPath, target)) {
        error = "the key was created in " + FileUtils::pathToGenericUtf8(target) +
                ", but the per-user setting could not be written: set JASPER_BUNDLE_SIGNING_KEY to that file";
        return false;
    }
    created = {id, fingerprint(publicKey), key.created, signs, true};
    writtenTo = target;
    return true;
}

bool bundlekeys::loadSigningKey(const fs::path& projectPath, BundleSigningKey& out, std::string& error) {
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    const BundlePublicKey* signing = file.signingKey();
    if (!signing) {
        error = "the project has no bundle signing key: " + keysNoKeyFix(projectPath);
        return false;
    }
    const BundleSecretLocation location = secretLocation(projectPath);
    if (location.source == BundleSecretLocation::Source::None) {
        error = "no secret key file is set for this project on this computer: set " + std::string(ENVIRONMENT) +
                " to the file Create Key wrote (it holds key " + signing->id + "), or create a new key (" + keysNoKeyFix(projectPath) + ")";
        return false;
    }
    std::error_code ec;
    const std::string where = FileUtils::pathToGenericUtf8(location.path) + " (from " + location.describe() + ")";
    if (!fs::is_regular_file(location.path, ec)) {
        error = "the secret key file " + where + " does not exist: restore it from your backup or point " + std::string(ENVIRONMENT) +
                " at it; a new key (" + keysNoKeyFix(projectPath) + ") reaches installed games only with an app update";
        return false;
    }
    nlohmann::json secret;
    std::string why;
    if (!keysReadSecret(location.path, secret, why)) {
        error = "the secret key file " + where + " " + why;
        return false;
    }
    bool found = false;
    for (const nlohmann::json& item : secret["signing"]) {
        if (!item.is_object() || !item.contains("seed") || !item["seed"].is_string()) continue;
        bundle::Ed25519Seed seed{};
        if (!parseHex(item["seed"].get<std::string>(), seed.data(), seed.size())) continue;
        if (bundle::ed25519PublicKey(seed) == signing->key) {
            out.id = signing->id;
            out.publicKey = signing->key;
            out.seed = seed;
            found = true;
        }
        bundle::wipe(std::span<uint8_t>(seed.data(), seed.size()));
        if (found) break;
    }
    if (!found) {
        error = "the secret key file " + where + " holds no key matching the project's signing key " + signing->id +
                " (EditorSettings/BundleSigning.yaml): point " + std::string(ENVIRONMENT) + " at the file that holds it, or create a new key";
        return false;
    }
    return true;
}

bool bundlekeys::removePublicKey(const fs::path& projectPath, const std::string& id, std::string& error) {
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    const auto found = std::find_if(file.keys.begin(), file.keys.end(), [&](const BundlePublicKey& key) { return key.id == id; });
    if (found == file.keys.end()) {
        error = "the project lists no bundle key " + id;
        return false;
    }
    if (id == file.signing) {
        error = "key " + id + " is the signing key: create a new key first (it becomes the signing one), then remove this one";
        return false;
    }
    file.keys.erase(found);
    const io::WriteResult written = write(projectPath, file);
    if (!written.ok()) {
        error = "EditorSettings/BundleSigning.yaml: " + io::describeWriteError(written);
        return false;
    }
    return true;
}

std::string bundlekeys::contentKeyIdText(const bundle::CipherKey& key) {
    const bundle::PackKeyId id = bundle::ownKeyId(key);
    return hex(id.data(), id.size());
}

std::vector<BundleContentKeyInfo> bundlekeys::contentKeys(const fs::path& projectPath) {
    std::vector<BundleContentKeyInfo> out;
    BundleSigningFile file;
    std::string error;
    if (!read(projectPath, file, error)) return out;
    const std::vector<std::string> secrets = secretIds(projectPath);
    for (const BundleContentKeyId& key : file.contentKeys)
        out.push_back({key.id, key.created, key.id == file.contentKey, std::find(secrets.begin(), secrets.end(), key.id) != secrets.end()});
    return out;
}

bool bundlekeys::hasContentKey(const fs::path& projectPath) {
    BundleSigningFile file;
    std::string error;
    return read(projectPath, file, error) && !file.contentKey.empty();
}

bool bundlekeys::createContentKey(const fs::path& projectPath, const fs::path& secretFile, BundleContentKeyInfo& created, fs::path& writtenTo,
                                  std::string& error, bool makeCurrent) {
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    const BundleSecretLocation location = secretLocation(projectPath);
    const fs::path target = keysSecretTarget(projectPath, secretFile);
    nlohmann::json secret;
    if (!keysOpenSecret(projectPath, target, secret, error)) return false;
    const std::string when = BuildReportHistory::isoTime(std::time(nullptr));
    const std::string id = keysAppendContentKey(secret, when);
    if (id.empty()) {
        error = "the operating system's random generator failed: no key was created";
        return false;
    }
    if (!keysStoreSecret(secret, target, error)) return false;
    file.contentKeys.push_back({id, when, YAML::Node(YAML::NodeType::Map)});
    const bool current = makeCurrent || file.contentKey.empty();
    if (current) file.contentKey = id;
    const io::WriteResult written = write(projectPath, file);
    if (!written.ok()) {
        error = "EditorSettings/BundleSigning.yaml: " + io::describeWriteError(written) + " (the content key was added to " +
                FileUtils::pathToGenericUtf8(target) + ")";
        return false;
    }
    if (location.source == BundleSecretLocation::Source::None && !AppSettings::setBundleSigningKeyPath(projectPath, target)) {
        error = "the content key was created in " + FileUtils::pathToGenericUtf8(target) +
                ", but the per-user setting could not be written: set JASPER_BUNDLE_SIGNING_KEY to that file";
        return false;
    }
    created = {id, when, current, true};
    writtenTo = target;
    return true;
}

bool bundlekeys::removeContentKey(const fs::path& projectPath, const std::string& id, std::string& error) {
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    const auto found = std::find_if(file.contentKeys.begin(), file.contentKeys.end(), [&](const BundleContentKeyId& key) { return key.id == id; });
    if (found == file.contentKeys.end()) {
        error = "the project lists no content key " + id;
        return false;
    }
    if (id == file.contentKey) {
        error = "content key " + id + " is the current one: create a new content key first (it becomes current), then remove this one";
        return false;
    }
    file.contentKeys.erase(found);
    const io::WriteResult written = write(projectPath, file);
    if (!written.ok()) {
        error = "EditorSettings/BundleSigning.yaml: " + io::describeWriteError(written);
        return false;
    }
    return true;
}

bool bundlekeys::loadContentKeys(const fs::path& projectPath, std::vector<BundleContentKey>& out, std::string& error) {
    out.clear();
    BundleSigningFile file;
    if (!read(projectPath, file, error)) return false;
    if (file.contentKey.empty()) {
        error = "Protect Content needs the project's content key, and the project has none: create it in Build Settings > Bundles > Create Key, "
                "or run `jasperengine-editor bundle create-key --content --project " + FileUtils::pathToGenericUtf8(projectPath) + "`";
        return false;
    }
    const BundleSecretLocation location = secretLocation(projectPath);
    if (location.source == BundleSecretLocation::Source::None) {
        error = "no secret key file is set for this project on this computer: set " + std::string(ENVIRONMENT) +
                " to the file that holds content key " + file.contentKey + " (the one Create Key wrote)";
        return false;
    }
    const std::string where = FileUtils::pathToGenericUtf8(location.path) + " (from " + location.describe() + ")";
    nlohmann::json secret;
    std::string why;
    std::error_code ec;
    if (!fs::is_regular_file(location.path, ec)) {
        error = "the secret key file " + where + " does not exist: restore it from your backup or point " + std::string(ENVIRONMENT) + " at it";
        return false;
    }
    if (!keysReadSecret(location.path, secret, why)) {
        error = "the secret key file " + where + " " + why;
        return false;
    }
    // the current key first, then the others in the project's order
    std::vector<std::string> wanted = {file.contentKey};
    for (const BundleContentKeyId& key : file.contentKeys)
        if (key.id != file.contentKey) wanted.push_back(key.id);
    for (const std::string& id : wanted) {
        bool found = false;
        for (const nlohmann::json& item : secret.value("content", nlohmann::json::array())) {
            if (!item.is_object() || !item.contains("key") || !item["key"].is_string()) continue;
            BundleContentKey key;
            if (!parseHex(item["key"].get<std::string>(), key.key.data(), key.key.size())) continue;
            if (contentKeyIdText(key.key) != id) continue;
            key.id = id;
            out.push_back(key);
            found = true;
            break;
        }
        if (!found) {
            out.clear();
            error = "the secret key file " + where + " holds no content key " + id + " (EditorSettings/BundleSigning.yaml lists it" +
                    (id == file.contentKey ? " as the current one" : "") + "): point " + std::string(ENVIRONMENT) +
                    " at the file that holds it" + (id == file.contentKey ? "" : ", or remove the key from the project's list");
            return false;
        }
    }
    secret = nlohmann::json();
    return true;
}

std::vector<std::string> bundlekeys::secretIds(const fs::path& projectPath) {
    std::vector<std::string> ids;
    const BundleSecretLocation location = secretLocation(projectPath);
    nlohmann::json secret;
    std::string error;
    std::error_code ec;
    if (location.path.empty() || !fs::is_regular_file(location.path, ec) || !keysReadSecret(location.path, secret, error)) return ids;
    // an id counts only when its secret is there and makes that id
    for (const nlohmann::json& item : secret["signing"]) {
        bundle::Ed25519Seed seed{};
        if (!item.is_object() || !item.contains("seed") || !item["seed"].is_string() || !parseHex(item["seed"].get<std::string>(), seed.data(), seed.size()))
            continue;
        ids.push_back(keyIdText(bundle::ed25519PublicKey(seed)));
        bundle::wipe(std::span<uint8_t>(seed.data(), seed.size()));
    }
    for (const nlohmann::json& item : secret.value("content", nlohmann::json::array())) {
        bundle::CipherKey key{};
        if (!item.is_object() || !item.contains("key") || !item["key"].is_string() || !parseHex(item["key"].get<std::string>(), key.data(), key.size()))
            continue;
        ids.push_back(contentKeyIdText(key));
        bundle::wipe(std::span<uint8_t>(key.data(), key.size()));
    }
    secret = nlohmann::json();
    return ids;
}

bool bundlekeys::chooseSigningKey(BundleSigningFile& file, const std::string& id, const std::vector<std::string>& secrets, std::string& error) {
    const bool listed = std::any_of(file.keys.begin(), file.keys.end(), [&](const BundlePublicKey& key) { return key.id == id; });
    if (!listed) {
        error = "the project lists no signing key " + id;
        return false;
    }
    if (std::find(secrets.begin(), secrets.end(), id) == secrets.end()) {
        error = "the secret key file on this computer does not hold key " + id + ": point " + std::string(ENVIRONMENT) + " at the file that does";
        return false;
    }
    file.signing = id;
    return true;
}

bool bundlekeys::chooseContentKey(BundleSigningFile& file, const std::string& id, const std::vector<std::string>& secrets, std::string& error) {
    const bool listed = std::any_of(file.contentKeys.begin(), file.contentKeys.end(), [&](const BundleContentKeyId& key) { return key.id == id; });
    if (!listed) {
        error = "the project lists no content key " + id;
        return false;
    }
    if (std::find(secrets.begin(), secrets.end(), id) == secrets.end()) {
        error = "the secret key file on this computer does not hold content key " + id + ": point " + std::string(ENVIRONMENT) + " at the file that does";
        return false;
    }
    file.contentKey = id;
    return true;
}

bool bundlekeys::dropKey(BundleSigningFile& file, const std::string& id, std::string& error) {
    if (id == file.signing) {
        error = "key " + id + " is the signing key: make another key the signing one first, then remove this one";
        return false;
    }
    if (id == file.contentKey) {
        error = "content key " + id + " is the current one: make another content key current first, then remove this one";
        return false;
    }
    const auto key = std::find_if(file.keys.begin(), file.keys.end(), [&](const BundlePublicKey& item) { return item.id == id; });
    if (key != file.keys.end()) {
        file.keys.erase(key);
        return true;
    }
    const auto content = std::find_if(file.contentKeys.begin(), file.contentKeys.end(), [&](const BundleContentKeyId& item) { return item.id == id; });
    if (content != file.contentKeys.end()) {
        file.contentKeys.erase(content);
        return true;
    }
    error = "the project lists no key " + id;
    return false;
}
