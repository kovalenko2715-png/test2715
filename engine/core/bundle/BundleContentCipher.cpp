// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "BundleSwitch.h"
#if JASPERENGINE_BUNDLES_ENABLED

#include "BundleContentCipher.h"

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

using namespace jasperengine;

namespace {

    int bundleCipherHexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    // XChaCha20 per entry: a StreamCipher is made for each call (its subkey depends on the nonce)
    class BundleKeyCipher final : public bundle::PackCipher {
    public:
        explicit BundleKeyCipher(const bundle::CipherKey& value): key(value) {}
        ~BundleKeyCipher() override { bundle::wipe(key); }
        BundleKeyCipher(const BundleKeyCipher&) = delete;
        BundleKeyCipher& operator=(const BundleKeyCipher&) = delete;

        void apply(std::span<const uint8_t, 24> nonce, uint64_t byteOffset, std::span<uint8_t> data) const override {
            bundle::CipherNonce full;
            for (size_t i = 0; i < full.size(); i++) full[i] = nonce[i];
            const bundle::StreamCipher cipher(key, full);
            cipher.apply(byteOffset, data);
        }

    private:
        bundle::CipherKey key;
    };

}

bool bundle::parseOwnKey(std::string_view text, CipherKey& out) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    if (text.size() != out.size() * 2) return false;
    CipherKey parsed;
    for (size_t i = 0; i < parsed.size(); i++) {
        const int high = bundleCipherHexDigit(text[i * 2]);
        const int low = bundleCipherHexDigit(text[i * 2 + 1]);
        if (high < 0 || low < 0) {
            wipe(parsed);
            return false;
        }
        parsed[i] = static_cast<uint8_t>(high * 16 + low);
    }
    out = parsed;
    wipe(parsed);
    return true;
}

bundle::PackKeyId bundle::ownKeyId(const CipherKey& key) {
    const CipherKey derived = deriveKey(key, "jasperengine.bundle.key-id", {});
    PackKeyId id{};
    for (size_t i = 0; i < id.size(); i++) id[i] = derived[i];
    return id;
}

std::shared_ptr<const bundle::PackCipher> bundle::makeContentCipher(const CipherKey& key) {
    return std::make_shared<BundleKeyCipher>(key);
}

bundle::PackNonce bundle::contentNonce(const CipherKey& key, std::string_view path, std::span<const uint8_t, 32> sha256OfPlainBytes) {
    // (memcpy: GCC 11 reports vector::insert from a span as an over-read under -Werror)
    std::vector<uint8_t> data(path.size() + sha256OfPlainBytes.size());
    if (!path.empty()) std::memcpy(data.data(), path.data(), path.size());
    std::memcpy(data.data() + path.size(), sha256OfPlainBytes.data(), sha256OfPlainBytes.size());
    return deriveNonce(key, "jasperengine.bundle.entry", data);
}

#endif  // JASPERENGINE_BUNDLES_ENABLED
