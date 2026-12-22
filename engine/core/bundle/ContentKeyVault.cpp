// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "ContentKeyVault.h"

#include "ApkSignature.h"
#include "BundleContentCipher.h"
#include "BundleContentLayer.h"
#include "Log.h"
#include "player/ContentManifest.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

#if defined(__ANDROID__)
#include <android/api-level.h>
#include <dlfcn.h>
#endif

namespace jasperengine::bundle {

namespace {

    void vaultPutLe(std::vector<uint8_t>& out, uint64_t value, int bytes) {
        for (int i = 0; i < bytes; i++) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    }

    void vaultXor(uint8_t* into, const uint8_t* from, size_t size) {
        for (size_t i = 0; i < size; i++) into[i] = static_cast<uint8_t>(into[i] ^ from[i]);
    }

    // the keystream of a sealed key: XChaCha20 under the key, the nonce derived from what is sealed
    constexpr size_t kVaultSealNonceBytes = 24;
    constexpr size_t kVaultSealMacBytes = 32;

}

struct ContentKeyVault::State {
    // what rebuilds one key: its id and the shares as stored (a block's), or the routine's entry
    struct Entry {
        PackKeyId keyId{};
        std::array<uint8_t, 96> stored{};
    };
    // the registered routine of a Compile build (generated, editor/bundle/ContentKeyRoutine)
    struct Compiled {
        CompiledKeyRoutine routine = nullptr;
        const PackKeyId* keyIds = nullptr;
        uint32_t count = 0;
        bool bound = false;
    };

    VaultContext context;
    std::vector<uint8_t> contextBytes;
    CertificateDigest certificate{};
    std::vector<Entry> entries;
    // a Compile build's routine; the entries then hold the ids only
    Compiled compiled;

    ~State() {
        for (Entry& entry : entries) wipe(entry.stored);
        wipe(certificate);
    }

    // the key of `entry` into `out`: what every read asks for, wiped by the caller
    void rebuild(size_t entry, CipherKey& out) const {
        if (compiled.routine) {
            compiled.routine(static_cast<uint32_t>(entry), out.data());
        } else {
            out = CipherKey{};
            for (uint32_t share = 0; share < 3; share++) {
                CipherKey stream = vaultShareStream(context, static_cast<uint32_t>(entry), share);
                vaultXor(stream.data(), entries[entry].stored.data() + share * 32, 32);
                vaultXor(out.data(), stream.data(), 32);
                wipe(stream);
            }
        }
        CipherKey mask = vaultMask(context, certificate);
        vaultXor(out.data(), mask.data(), mask.size());
        wipe(mask);
    }

    // the entry that rebuilds the key of `id` here (a bound build: the one of this certificate);
    // SIZE_MAX when none does
    size_t entryOf(const PackKeyId& id) const {
        for (size_t i = 0; i < entries.size(); i++) {
            if (entries[i].keyId != id) continue;
            CipherKey key{};
            rebuild(i, key);
            const bool opens = ownKeyId(key) == id;
            wipe(key);
            if (opens) return i;
        }
        return SIZE_MAX;
    }
};

namespace {

    ContentKeyVault::State::Compiled& vaultCompiled() {
        static ContentKeyVault::State::Compiled compiled;
        return compiled;
    }

    // A pack cipher that holds no key: it rebuilds it for each piece it decrypts, then wipes it
    class VaultCipher final : public PackCipher {
    public:
        VaultCipher(std::shared_ptr<const ContentKeyVault::State> owner, size_t index): state(std::move(owner)), entry(index) {}

        void apply(std::span<const uint8_t, 24> nonce, uint64_t byteOffset, std::span<uint8_t> data) const override {
            CipherKey key{};
            state->rebuild(entry, key);
            CipherNonce full;
            std::memcpy(full.data(), nonce.data(), full.size());
            const StreamCipher cipher(key, full);
            wipe(key);
            cipher.apply(byteOffset, data);
        }

    private:
        std::shared_ptr<const ContentKeyVault::State> state;
        size_t entry;
    };

    std::shared_ptr<const ContentKeyVault::State> vaultParse(const VaultContext& context, std::span<const uint8_t> block,
                                                            const CertificateDigest& certificate, const ContentKeyVault::State::Compiled* compiled,
                                                            std::string& error) {
        auto state = std::make_shared<ContentKeyVault::State>();
        state->context = context;
        state->contextBytes = vaultContextBytes(context);
        // A debug-signed APK has an installed certificate too. Only bound builds used
        // it in the writer's mask. The compiled routine and the block each say which.
        if (compiled && compiled->routine) {
            if (compiled->bound) state->certificate = certificate;
            state->compiled = *compiled;
            for (uint32_t i = 0; i < compiled->count; i++) {
                ContentKeyVault::State::Entry entry;
                entry.keyId = compiled->keyIds[i];
                state->entries.push_back(entry);
            }
            return state;
        }
        if (block.size() < KeyBlockLayout::HEADER_BYTES || std::memcmp(block.data(), KeyBlockLayout::MAGIC, sizeof(KeyBlockLayout::MAGIC)) != 0) {
            error = "the content pack carries no key block";
            return nullptr;
        }
        if (block[4] != KeyBlockLayout::VERSION) {
            error = "the content pack's key block is of another version (needs_app_update)";
            return nullptr;
        }
        const size_t count = static_cast<size_t>(block[6]) | (static_cast<size_t>(block[7]) << 8);
        if (count == 0 || block.size() != KeyBlockLayout::HEADER_BYTES + count * KeyBlockLayout::ENTRY_BYTES) {
            error = "the content pack's key block is damaged";
            return nullptr;
        }
        if ((block[5] & KeyBlockLayout::FLAG_BOUND) != 0) state->certificate = certificate;
        for (size_t i = 0; i < count; i++) {
            const uint8_t* at = block.data() + KeyBlockLayout::HEADER_BYTES + i * KeyBlockLayout::ENTRY_BYTES;
            ContentKeyVault::State::Entry entry;
            std::memcpy(entry.keyId.data(), at, entry.keyId.size());
            std::memcpy(entry.stored.data(), at + entry.keyId.size(), entry.stored.size());
            state->entries.push_back(entry);
        }
        return state;
    }

    std::shared_ptr<const ResourcePack::ContentLayer> vaultOpenPack(std::shared_ptr<BundlePack> pack, std::string& error) {
        if (!pack->isEncrypted()) {
            error = "the content pack is not encrypted";
            return nullptr;
        }
        std::vector<uint8_t> block;
        pack->clearBlock(block);
        VaultContext context;
        context.playerId = player::runtimePlayerId();
        context.stamp = pack->envelope().buildStamp;
        context.packKeyId = pack->envelope().keyId;
        ContentKeyVault& vault = ContentKeyVault::game();
        if (!vault.load(context, block, installedCertificate(), error)) return nullptr;
        std::string why;
        if (pack->unlock(vault.projectCipher(context.packKeyId), &why) != PackStatus::Ok) {
            error = "the content key this game rebuilds does not open its content pack";
            return nullptr;
        }
        setContentKeyProvider(&vault);
        return std::make_shared<PackContentLayer>(std::move(pack), "the content pack");
    }

}

std::vector<uint8_t> vaultContextBytes(const VaultContext& context) {
    std::vector<uint8_t> out(context.playerId.begin(), context.playerId.end());
    out.push_back(0);
    vaultPutLe(out, context.stamp, 8);
    out.insert(out.end(), context.packKeyId.begin(), context.packKeyId.end());
    return out;
}

CipherKey vaultMask(const VaultContext& context, const CertificateDigest& certificate) {
    std::vector<uint8_t> data = vaultContextBytes(context);
    data.insert(data.end(), certificate.begin(), certificate.end());
    const CipherKey mask = deriveKey(CipherKey{}, "jasperengine.vault.mask", data);
    wipe(data);
    return mask;
}

CipherKey vaultShareStream(const VaultContext& context, uint32_t entry, uint32_t share) {
    std::vector<uint8_t> data = vaultContextBytes(context);
    vaultPutLe(data, entry, 4);
    vaultPutLe(data, share, 4);
    return deriveKey(CipherKey{}, "jasperengine.vault.share", data);
}

void setCompiledKeyRoutine(CompiledKeyRoutine routine, const PackKeyId* keyIds, uint32_t count, bool bound) {
    ContentKeyVault::State::Compiled& compiled = vaultCompiled();
    compiled.routine = routine;
    compiled.keyIds = keyIds;
    compiled.count = count;
    compiled.bound = bound;
}

ContentKeyVault::ContentKeyVault() = default;
ContentKeyVault::~ContentKeyVault() = default;

bool ContentKeyVault::load(const VaultContext& context, std::span<const uint8_t> block, const CertificateDigest& certificate, std::string& error) {
    std::shared_ptr<const State> parsed = vaultParse(context, block, certificate, &vaultCompiled(), error);
    if (!parsed) return false;
    state = std::move(parsed);
    return true;
}

bool ContentKeyVault::loadBlock(const VaultContext& context, std::span<const uint8_t> block, const CertificateDigest& certificate, std::string& error) {
    std::shared_ptr<const State> parsed = vaultParse(context, block, certificate, nullptr, error);
    if (!parsed) return false;
    state = std::move(parsed);
    return true;
}

bool ContentKeyVault::loaded() const {
    return state != nullptr;
}

std::vector<PackKeyId> ContentKeyVault::keyIds() const {
    std::vector<PackKeyId> ids;
    if (!state) return ids;
    for (const State::Entry& entry : state->entries)
        if (std::find(ids.begin(), ids.end(), entry.keyId) == ids.end()) ids.push_back(entry.keyId);
    return ids;
}

std::shared_ptr<const PackCipher> ContentKeyVault::projectCipher(const PackKeyId& id) const {
    if (!state) return nullptr;
    const size_t entry = state->entryOf(id);
    if (entry == SIZE_MAX) return nullptr;
    return std::make_shared<VaultCipher>(state, entry);
}

std::shared_ptr<const PackCipher> ContentKeyVault::catalogCipher() const {
    // the current key: the block lists it first (R65)
    if (!state || state->entries.empty()) return nullptr;
    return projectCipher(state->entries.front().keyId);
}

bool ContentKeyVault::seal(std::string_view plain, std::string& sealed, std::string& error) const {
    const size_t entry = state && !state->entries.empty() ? state->entryOf(state->entries.front().keyId) : SIZE_MAX;
    if (entry == SIZE_MAX) {
        error = "this game's content key cannot be rebuilt: a key cannot be kept";
        return false;
    }
    CipherKey key{};
    state->rebuild(entry, key);
    const CipherNonce nonce = deriveNonce(key, "jasperengine.vault.seal",
                                          std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(plain.data()), plain.size()));
    std::vector<uint8_t> body(nonce.begin(), nonce.end());
    body.insert(body.end(), plain.begin(), plain.end());
    const StreamCipher cipher(key, nonce);
    cipher.apply(0, std::span<uint8_t>(body.data() + kVaultSealNonceBytes, plain.size()));
    const CipherKey mac = deriveKey(key, "jasperengine.vault.seal-mac", body);
    wipe(key);
    body.insert(body.end(), mac.begin(), mac.end());
    sealed.assign(body.begin(), body.end());
    return true;
}

bool ContentKeyVault::unseal(std::string_view sealed, std::string& plain) const {
    if (!state || sealed.size() < kVaultSealNonceBytes + kVaultSealMacBytes) return false;
    const std::span<const uint8_t> bytes(reinterpret_cast<const uint8_t*>(sealed.data()), sealed.size());
    const std::span<const uint8_t> body = bytes.first(bytes.size() - kVaultSealMacBytes);
    // a key sealed before a rotation opens with the key that was current then
    for (const PackKeyId& id : keyIds()) {
        const size_t entry = state->entryOf(id);
        if (entry == SIZE_MAX) continue;
        CipherKey key{};
        state->rebuild(entry, key);
        const CipherKey mac = deriveKey(key, "jasperengine.vault.seal-mac", body);
        if (std::memcmp(mac.data(), bytes.data() + body.size(), kVaultSealMacBytes) != 0) {
            wipe(key);
            continue;
        }
        CipherNonce nonce;
        std::memcpy(nonce.data(), body.data(), nonce.size());
        plain.assign(reinterpret_cast<const char*>(body.data()) + kVaultSealNonceBytes, body.size() - kVaultSealNonceBytes);
        const StreamCipher cipher(key, nonce);
        wipe(key);
        cipher.apply(0, std::span<uint8_t>(reinterpret_cast<uint8_t*>(plain.data()), plain.size()));
        return true;
    }
    return false;
}

ContentKeyVault& ContentKeyVault::game() {
    // (never destroyed: a read at process exit must not meet a freed vault)
    static ContentKeyVault* vault = new ContentKeyVault();
    return *vault;
}

CertificateDigest installedCertificate() {
    CertificateDigest digest{};
#if defined(__ANDROID__)
    // the installed APK is mapped into the process (its resources, its assets): its path from the
    // maps, not from an API a hook could answer for. Other packages' APKs are mapped as well (a
    // WebView's, Play services'), before it at times: the one taken is the base.apk of the install
    // directory this library's own code was loaded from, and none when it is not mapped
    std::ifstream file("/proc/self/maps");
    std::ostringstream maps;
    maps << file.rdbuf();
    Dl_info self{};
    const char* ownCode = dladdr(reinterpret_cast<const void*>(&installedCertificate), &self) != 0 && self.dli_fname ? self.dli_fname : "";
    const std::string apk = installedApkPath(maps.str(), ownCode);
    if (apk.empty()) {
        Log::error("Content protection: the base.apk installed with this game's code (%s) is not mapped: no certificate to bind its content key to", ownCode);
        return digest;
    }
    std::vector<ApkSigner> signers;
    if (!apkSigners(apk, signers)) return digest;
    if (const ApkSigner* signer = apkSignerForApiLevel(signers, static_cast<uint32_t>(android_get_device_api_level()))) digest = signer->certificateSha256;
#endif
    return digest;
}

std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(const std::filesystem::path& path, std::string& error) {
    auto pack = std::make_shared<BundlePack>();
    if (pack->openFile(path, &error) != PackStatus::Ok) return nullptr;
    return vaultOpenPack(std::move(pack), error);
}

std::shared_ptr<const ResourcePack::ContentLayer> openProtectedContent(std::span<const uint8_t> bytes, std::string& error) {
    auto pack = std::make_shared<BundlePack>();
    if (pack->openMemory(bytes, &error) != PackStatus::Ok) return nullptr;
    return vaultOpenPack(std::move(pack), error);
}

}  // namespace jasperengine::bundle

#endif  // JASPERENGINE_BUNDLES_ENABLED
