// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// Protect Content (docs/specs/content-bundles.md R50 to R65): the project's content keys in the secret
// file and their rotation; the key vault (a prebuilt build's key block, a Compile build's generated
// routine, the certificate binding of an Android build) rebuilding the keys and hiding them; an
// encrypted pack through BundlePack and the vault; the catalog under the content key; Lua as
// bytecode; and what decrypting adds to a read (R63).

#include <gtest/gtest.h>

#include "bundle/BundleCatalogFile.h"
#include "bundle/BundleContentCipher.h"
#include "bundle/BundleExport.h"
#include "bundle/BundleKeys.h"
#include "bundle/BundlePack.h"
#include "bundle/BundlePackWriter.h"
#include "bundle/BundleSigning.h"
#include "bundle/ContentKeyRoutine.h"
#include "bundle/ContentKeyVault.h"
#include "bundle/ContentKeyVaultWriter.h"
#include "bundle/ContentProtection.h"
#include "support/EditorTestSupport.h"
#include "support/PosixCompat.h"
#include "support/TestTempDir.h"
#include "util/Sha256.h"

#include "lua.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

namespace ContentProtectionTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;
namespace jb = jasperengine::bundle;

namespace {

    std::string fileText(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    void writeText(const fs::path& file, const std::string& text) {
        fs::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary) << text;
    }

    struct SecretVariable {
        explicit SecretVariable(const fs::path& file) { setenv(bundlekeys::ENVIRONMENT, file.string().c_str(), 1); }
        ~SecretVariable() { unsetenv(bundlekeys::ENVIRONMENT); }
        SecretVariable(const SecretVariable&) = delete;
        SecretVariable& operator=(const SecretVariable&) = delete;
    };

    struct KeyProject {
        jasperengine::test::TestTempDir project{"content-keys-project"};
        jasperengine::test::TestTempDir secrets{"content-keys-secrets"};
    };

    BundleContentKey makeKey(uint8_t seed) {
        BundleContentKey key;
        for (size_t i = 0; i < key.key.size(); i++) key.key[i] = static_cast<uint8_t>(seed * 31 + i * 7 + 1);
        key.id = bundlekeys::contentKeyIdText(key.key);
        return key;
    }

    jb::VaultContext makeContext(uint64_t stamp, const BundleContentKey& current, const std::string& player = "linux-x86_64-glcore-release") {
        jb::VaultContext context;
        context.playerId = player;
        context.stamp = stamp;
        context.packKeyId = jb::ownKeyId(current.key);
        return context;
    }

    bool holds(const std::vector<uint8_t>& haystack, const uint8_t* needle, size_t size) {
        return std::search(haystack.begin(), haystack.end(), needle, needle + size) != haystack.end();
    }

    bool holds(const std::string& haystack, const std::string& needle) { return haystack.find(needle) != std::string::npos; }

    std::string hexOf(const uint8_t* bytes, size_t size) { return bundlekeys::hex(bytes, size); }

    // the key a cipher holds, read back: it decrypts zeros into its key stream, which the real key's
    // stream must equal
    bool cipherIsKey(const std::shared_ptr<const jb::PackCipher>& cipher, const jb::CipherKey& key) {
        if (!cipher) return false;
        std::array<uint8_t, 24> nonce{};
        nonce[3] = 9;
        std::vector<uint8_t> a(96, 0), b(96, 0);
        cipher->apply(nonce, 5, a);
        jb::makeContentCipher(key)->apply(nonce, 5, b);
        return a == b;
    }

    // the shares a block's entry stores, as the writer derives them (S1, S2, then S3 = key ^ mask ^ S1 ^ S2)
    std::array<jb::CipherKey, 3> blockShares(const jb::VaultContext& context, const BundleContentKey& key, uint32_t entry,
                                             const jb::CertificateDigest& certificate) {
        std::array<jb::CipherKey, 3> shares;
        for (uint32_t i = 0; i < 2; i++) {
            std::vector<uint8_t> data = jb::vaultContextBytes(context);
            for (int b = 0; b < 4; b++) data.push_back(static_cast<uint8_t>(entry >> (8 * b)));
            shares[i] = jb::deriveKey(key.key, i == 0 ? "jasperengine.vault.split.1" : "jasperengine.vault.split.2", data);
        }
        const jb::CipherKey mask = jb::vaultMask(context, certificate);
        for (size_t j = 0; j < 32; j++) shares[2][j] = static_cast<uint8_t>(key.key[j] ^ mask[j] ^ shares[0][j] ^ shares[1][j]);
        return shares;
    }

    // a protected pack of `files` written with the writer the export uses
    bool writeEncryptedPack(const fs::path& output, const BundleContentKey& key, const std::vector<std::pair<std::string, std::string>>& files,
                            std::vector<uint8_t> clearBlock, std::string& error) {
        BundlePackOptions options;
        options.envelope.buildStamp = 1234;
        options.envelope.platform = "linux";
        options.envelope.keyId = jb::ownKeyId(key.key);
        options.cipher = jb::makeContentCipher(key.key);
        const jb::CipherKey nonceKey = key.key;
        options.nonces = [nonceKey](std::string_view path, std::span<const uint8_t, 32> sha) { return jb::contentNonce(nonceKey, path, sha); };
        options.clearBlock = std::move(clearBlock);
        options.compressionLevel = 1;
        BundlePackWriter writer(options);
        std::vector<BundlePackInput> inputs;
        for (const auto& [path, text] : files) {
            BundlePackInput input;
            input.path = path;
            input.bytes.assign(text.begin(), text.end());
            inputs.push_back(std::move(input));
        }
        BundlePackStats stats;
        return writer.add(std::move(inputs), error) && writer.write(output, stats, error);
    }

    std::vector<uint8_t> fileBytes(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // a chunk's error message when it runs
    std::string chunkError(const std::string& bytes) {
        lua_State* L = luaL_newstate();
        luaL_openlibs(L);
        std::string out;
        if (luaL_loadbufferx(L, bytes.data(), bytes.size(), "=ignored", "b") != LUA_OK || lua_pcall(L, 0, 0, 0) != LUA_OK)
            out = lua_tostring(L, -1) ? lua_tostring(L, -1) : "";
        lua_close(L);
        return out;
    }

}

// ---------------------------------------------------------------- content keys (R53)

TEST(ContentKeys, CreateKeyMakesTheFirstContentKeyAndRotationKeepsTheOlderOnes) {
    KeyProject dirs;
    const fs::path secret = dirs.secrets.path() / "game.jbkey";
    SecretVariable variable(secret);
    BundleKeyInfo signing;
    fs::path writtenTo;
    std::string error;
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), signing, writtenTo, error)) << error;
    std::vector<BundleContentKeyInfo> listed = bundlekeys::contentKeys(dirs.project.path());
    ASSERT_EQ(listed.size(), 1u);
    EXPECT_TRUE(listed[0].current);
    EXPECT_EQ(listed[0].id.size(), 32u);
    const std::string first = listed[0].id;
    // a second signing key (signing rotation) adds no content key
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), signing, writtenTo, error)) << error;
    EXPECT_EQ(bundlekeys::contentKeys(dirs.project.path()).size(), 1u);

    std::vector<BundleContentKey> keys;
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    ASSERT_EQ(keys.size(), 1u);
    EXPECT_EQ(keys[0].id, first);
    EXPECT_EQ(bundlekeys::contentKeyIdText(keys[0].key), first);
    // the project lists the id, never the key
    const std::string publicText = fileText(bundlekeys::publicKeysFile(dirs.project.path()));
    EXPECT_TRUE(holds(publicText, first)) << publicText;
    EXPECT_FALSE(holds(publicText, hexOf(keys[0].key.data(), keys[0].key.size())));
    EXPECT_TRUE(holds(fileText(secret), hexOf(keys[0].key.data(), keys[0].key.size())));

    // rotation: a new current key, the older one still carried (after it)
    BundleContentKeyInfo second;
    ASSERT_TRUE(bundlekeys::createContentKey(dirs.project.path(), fs::path(), second, writtenTo, error)) << error;
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_EQ(keys[0].id, second.id);
    EXPECT_EQ(keys[1].id, first);
    // the current one cannot go; an older one drops from later builds
    EXPECT_FALSE(bundlekeys::removeContentKey(dirs.project.path(), second.id, error));
    EXPECT_TRUE(holds(error, "create a new content key first")) << error;
    ASSERT_TRUE(bundlekeys::removeContentKey(dirs.project.path(), first, error)) << error;
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    ASSERT_EQ(keys.size(), 1u);
    EXPECT_EQ(keys[0].id, second.id);
}

TEST(ContentKeys, ListRoundTripsWithUnknownKeysAndMissingKeysNameTheFix) {
    KeyProject dirs;
    const fs::path secret = dirs.secrets.path() / "game.jbkey";
    std::string error;
    std::vector<BundleContentKey> keys;
    // no content key: the fix is Create Key
    EXPECT_FALSE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error));
    EXPECT_TRUE(holds(error, "create-key --content")) << error;

    const BundleContentKey key = makeKey(3);
    const std::string text = "formatVersion: 1\ncontentKey: \"" + key.id + "\"\ncontentKeys:\n  - id: \"" + key.id +
                             "\"\n    created: \"2026-12-11T00:00:00Z\"\n    note: kept\nlater: {b: 2}\n";
    writeText(bundlekeys::publicKeysFile(dirs.project.path()), text);
    BundleSigningFile file;
    ASSERT_TRUE(bundlekeys::read(dirs.project.path(), file, error)) << error;
    const std::string encoded = bundlekeys::encode(file);
    EXPECT_TRUE(holds(encoded, "note: kept")) << encoded;
    EXPECT_TRUE(holds(encoded, "later")) << encoded;
    BundleSigningFile again;
    ASSERT_TRUE(bundlekeys::parse(encoded, again, error)) << error;
    EXPECT_EQ(bundlekeys::encode(again), encoded);
    // a current id the list does not have is refused
    EXPECT_FALSE(bundlekeys::parse("formatVersion: 1\ncontentKey: \"00000000000000000000000000000000\"\n", again, error));

    // the secret file must hold every listed key
    SecretVariable variable(secret);
    writeText(secret, "{\"format\": \"jasperengine-bundle-keys\", \"version\": 1, \"signing\": [], \"content\": [], \"future\": 1}\n");
    EXPECT_FALSE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error));
    EXPECT_TRUE(holds(error, "holds no content key " + key.id)) << error;
    writeText(secret, "{\"format\": \"jasperengine-bundle-keys\", \"version\": 1, \"signing\": [], \"content\": [{\"id\": \"" + key.id +
                          "\", \"key\": \"" + hexOf(key.key.data(), key.key.size()) + "\"}], \"future\": 1}\n");
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    EXPECT_EQ(keys.front().key, key.key);
    // a rotation keeps what this version does not know in the secret file
    BundleContentKeyInfo made;
    fs::path writtenTo;
    ASSERT_TRUE(bundlekeys::createContentKey(dirs.project.path(), fs::path(), made, writtenTo, error)) << error;
    EXPECT_TRUE(holds(fileText(secret), "future")) << fileText(secret);
}

TEST(ContentKeys, RotationWithKeepSigningListsTheKeyAndTheSwitchSigns) {
    KeyProject dirs;
    const fs::path secret = dirs.secrets.path() / "game.jbkey";
    SecretVariable variable(secret);
    BundleKeyInfo first, second;
    fs::path writtenTo;
    std::string error;
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), first, writtenTo, error)) << error;
    // the first key signs whatever is asked: there is no other
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), second, writtenTo, error, false)) << error;
    EXPECT_FALSE(second.signing);
    std::vector<BundleKeyInfo> listed = bundlekeys::list(dirs.project.path());
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_TRUE(listed[0].signing);
    EXPECT_FALSE(listed[1].signing);
    EXPECT_TRUE(listed[0].secretAvailable && listed[1].secretAvailable);
    BundleSigningKey key;
    ASSERT_TRUE(bundlekeys::loadSigningKey(dirs.project.path(), key, error)) << error;
    EXPECT_EQ(key.id, first.id);
    // every listed key goes into builds, the kept one included
    EXPECT_EQ(bundlekeys::publicKeys(dirs.project.path()).size(), 2u);

    // the switch: an edit of the public list alone
    BundleSigningFile file;
    ASSERT_TRUE(bundlekeys::read(dirs.project.path(), file, error)) << error;
    const std::string secretBefore = fileText(secret);
    EXPECT_FALSE(bundlekeys::chooseSigningKey(file, "0000000000000000", bundlekeys::secretIds(dirs.project.path()), error));
    EXPECT_FALSE(bundlekeys::chooseSigningKey(file, second.id, {first.id}, error));
    EXPECT_TRUE(holds(error, "does not hold key")) << error;
    ASSERT_TRUE(bundlekeys::chooseSigningKey(file, second.id, bundlekeys::secretIds(dirs.project.path()), error)) << error;
    ASSERT_TRUE(bundlekeys::write(dirs.project.path(), file).ok());
    ASSERT_TRUE(bundlekeys::loadSigningKey(dirs.project.path(), key, error)) << error;
    EXPECT_EQ(key.id, second.id);
    EXPECT_EQ(fileText(secret), secretBefore);

    // Remove: never the key that signs or the current content key; another one goes
    ASSERT_TRUE(bundlekeys::read(dirs.project.path(), file, error)) << error;
    EXPECT_FALSE(bundlekeys::dropKey(file, second.id, error));
    EXPECT_TRUE(holds(error, "signing key")) << error;
    EXPECT_FALSE(bundlekeys::dropKey(file, file.contentKey, error));
    EXPECT_TRUE(holds(error, "current one")) << error;
    EXPECT_FALSE(bundlekeys::dropKey(file, "ffffffffffffffff", error));
    ASSERT_TRUE(bundlekeys::dropKey(file, first.id, error)) << error;
    EXPECT_EQ(file.keys.size(), 1u);

    // a content key kept for later, then made current
    BundleContentKeyInfo kept;
    ASSERT_TRUE(bundlekeys::createContentKey(dirs.project.path(), fs::path(), kept, writtenTo, error, false)) << error;
    EXPECT_FALSE(kept.current);
    std::vector<BundleContentKey> keys;
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_NE(keys[0].id, kept.id);
    ASSERT_TRUE(bundlekeys::read(dirs.project.path(), file, error)) << error;
    ASSERT_TRUE(bundlekeys::chooseContentKey(file, kept.id, bundlekeys::secretIds(dirs.project.path()), error)) << error;
    ASSERT_TRUE(bundlekeys::write(dirs.project.path(), file).ok());
    ASSERT_TRUE(bundlekeys::loadContentKeys(dirs.project.path(), keys, error)) << error;
    EXPECT_EQ(keys[0].id, kept.id);
}

// ---------------------------------------------------------------- the vault (R59, R61)

TEST(ContentKeyVault, BlockRebuildsEveryKeyAndHoldsNoKeyOrShare) {
    const std::vector<BundleContentKey> keys = {makeKey(1), makeKey(2)};
    const jb::VaultContext context = makeContext(1700000000, keys[0]);
    const std::vector<uint8_t> block = vaultwriter::encodeKeyBlock(context, keys, {});
    jb::ContentKeyVault vault;
    std::string error;
    ASSERT_TRUE(vault.loadBlock(context, block, jb::CertificateDigest{}, error)) << error;
    ASSERT_EQ(vault.keyIds().size(), 2u);
    EXPECT_EQ(vault.keyIds()[0], jb::ownKeyId(keys[0].key));
    for (const BundleContentKey& key : keys) EXPECT_TRUE(cipherIsKey(vault.projectCipher(jb::ownKeyId(key.key)), key.key));
    // the catalog's is the current key
    EXPECT_TRUE(cipherIsKey(vault.catalogCipher(), keys[0].key));
    EXPECT_EQ(vault.projectCipher(jb::ownKeyId(makeKey(9).key)), nullptr);

    // no key and no share as bytes anywhere in the block
    for (uint32_t e = 0; e < keys.size(); e++) {
        EXPECT_FALSE(holds(block, keys[e].key.data(), 32));
        for (const jb::CipherKey& share : blockShares(context, keys[e], e, jb::CertificateDigest{})) EXPECT_FALSE(holds(block, share.data(), 32));
    }
    // one byte changed: another key (the vault no longer rebuilds that one)
    for (size_t at : {size_t(8 + 16), size_t(8 + 16 + 40), size_t(8 + 16 + 95)}) {
        std::vector<uint8_t> changed = block;
        changed[at] ^= 0x01;
        jb::ContentKeyVault other;
        ASSERT_TRUE(other.loadBlock(context, changed, jb::CertificateDigest{}, error)) << error;
        EXPECT_EQ(other.projectCipher(jb::ownKeyId(keys[0].key)), nullptr) << at;
    }
    // what the build spreads its context over: another player or another stamp rebuilds another key
    jb::ContentKeyVault moved;
    ASSERT_TRUE(moved.loadBlock(makeContext(1700000000, keys[0], "windows-x86_64-d3d11-release"), block, jb::CertificateDigest{}, error));
    EXPECT_EQ(moved.projectCipher(jb::ownKeyId(keys[0].key)), nullptr);
    ASSERT_TRUE(moved.loadBlock(makeContext(1700000001, keys[0]), block, jb::CertificateDigest{}, error));
    EXPECT_EQ(moved.projectCipher(jb::ownKeyId(keys[0].key)), nullptr);
    // a damaged block is refused
    EXPECT_FALSE(moved.loadBlock(context, std::vector<uint8_t>(block.begin(), block.end() - 1), jb::CertificateDigest{}, error));
}

TEST(ContentKeyVault, CertificateBindingOpensOnlyWithAnAllowedCertificate) {
    const std::vector<BundleContentKey> keys = {makeKey(4)};
    const jb::VaultContext context = makeContext(42, keys[0], "android-arm64-gles3-release");
    jb::CertificateDigest upload{}, play{}, stranger{};
    upload.fill(0x11);
    play.fill(0x22);
    stranger.fill(0x33);
    const std::vector<uint8_t> block = vaultwriter::encodeKeyBlock(context, keys, {upload, play});
    EXPECT_EQ(block[5] & jb::KeyBlockLayout::FLAG_BOUND, jb::KeyBlockLayout::FLAG_BOUND);
    std::string error;
    for (const jb::CertificateDigest& allowed : {upload, play}) {
        jb::ContentKeyVault vault;
        ASSERT_TRUE(vault.loadBlock(context, block, allowed, error)) << error;
        EXPECT_TRUE(cipherIsKey(vault.projectCipher(jb::ownKeyId(keys[0].key)), keys[0].key));
    }
    // a re-signed APK: no entry rebuilds the key, so the content does not decrypt
    for (const jb::CertificateDigest& wrong : {stranger, jb::CertificateDigest{}}) {
        jb::ContentKeyVault vault;
        ASSERT_TRUE(vault.loadBlock(context, block, wrong, error)) << error;
        EXPECT_EQ(vault.projectCipher(jb::ownKeyId(keys[0].key)), nullptr);
        EXPECT_EQ(vault.catalogCipher(), nullptr);
    }
    // neither certificate's digest nor any share is in the block
    EXPECT_FALSE(holds(block, upload.data(), 32));
    for (uint32_t e = 0; e < 2; e++)
        for (const jb::CipherKey& share : blockShares(context, keys[0], e, e == 0 ? upload : play)) EXPECT_FALSE(holds(block, share.data(), 32));
}

TEST(ContentKeyVault, AndroidUsesTheInstalledCertificateOnlyWhenTheBuildIsBound) {
    const BundleContentKey key = makeKey(5);
    jb::CertificateDigest installed{}, other{};
    installed.fill(0x49);
    other.fill(0x52);
    std::string error;
    const auto player = makeContext(42, key, "android-x64-gles3-release");
    const auto block = vaultwriter::encodeKeyBlock(player, {key}, {});
    jb::ContentKeyVault prebuilt;
    ASSERT_TRUE(prebuilt.loadBlock(player, block, installed, error)) << error;
    EXPECT_TRUE(cipherIsKey(prebuilt.projectCipher(player.packKeyId), key.key));

    // Register the writer's operations just as a Compile game's content_keys.cpp does.
    const auto context = makeContext(42, key, "");
    for (bool bound : {false, true}) {
        std::vector<jb::CertificateDigest> allowed;
        if (bound) allowed.push_back(installed);
        const auto routine = vaultwriter::generateKeyRoutine(context, {key}, allowed);
        ASSERT_EQ(routine.entries.size(), 1u);
        ASSERT_EQ(routine.bound, bound);
        static const vaultwriter::RoutineEntry* entry = nullptr;
        entry = &routine.entries.front();
        struct ResetRoutine {
            ~ResetRoutine() {
                jb::setCompiledKeyRoutine(nullptr, nullptr, 0, false);
                entry = nullptr;
            }
        } reset;
        jb::setCompiledKeyRoutine([](uint32_t, uint8_t* out) {
            const auto bytes = vaultwriter::runEntry(*entry);
            std::copy(bytes.begin(), bytes.end(), out);
        }, &entry->keyId, 1, routine.bound);
        for (const auto& certificate : {installed, other, jb::CertificateDigest{}}) {
            jb::ContentKeyVault compiled;
            ASSERT_TRUE(compiled.load(context, {}, certificate, error)) << error;
            const auto cipher = compiled.projectCipher(context.packKeyId);
            if (bound && certificate != installed) {
                EXPECT_EQ(cipher, nullptr);
            } else {
                EXPECT_TRUE(cipherIsKey(cipher, key.key));
            }
        }
    }
}

TEST(ContentKeyVault, SealedKeysOpenAfterARotation) {
    const BundleContentKey older = makeKey(5);
    const BundleContentKey newer = makeKey(6);
    jb::ContentKeyVault before, after;
    std::string error;
    const jb::VaultContext first = makeContext(1, older);
    ASSERT_TRUE(before.loadBlock(first, vaultwriter::encodeKeyBlock(first, {older}, {}), jb::CertificateDigest{}, error)) << error;
    const jb::VaultContext second = makeContext(2, newer);
    ASSERT_TRUE(after.loadBlock(second, vaultwriter::encodeKeyBlock(second, {newer, older}, {}), jb::CertificateDigest{}, error)) << error;
    const std::string plain = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    std::string sealed, opened;
    ASSERT_TRUE(before.seal(plain, sealed, error)) << error;
    EXPECT_FALSE(holds(sealed, plain));
    ASSERT_TRUE(after.unseal(sealed, opened));
    EXPECT_EQ(opened, plain);
    sealed[30] ^= 1;
    EXPECT_FALSE(after.unseal(sealed, opened));
    jb::ContentKeyVault empty;
    EXPECT_FALSE(empty.seal(plain, sealed, error));
}

TEST(ContentKeyRoutine, GeneratedRoutineRebuildsTheKeyAndDiffersPerBuild) {
    const std::vector<BundleContentKey> keys = {makeKey(7), makeKey(8)};
    const jb::VaultContext contextA = makeContext(1000, keys[0], "");
    const jb::VaultContext contextB = makeContext(2000, keys[0], "");
    const vaultwriter::KeyRoutine a = vaultwriter::generateKeyRoutine(contextA, keys, {});
    const vaultwriter::KeyRoutine b = vaultwriter::generateKeyRoutine(contextB, keys, {});
    ASSERT_EQ(a.entries.size(), 2u);
    const std::string sourceA = vaultwriter::keyRoutineSource(a);
    const std::string sourceB = vaultwriter::keyRoutineSource(b);
    // two builds (two stamps) get different routines; the same stamp the same one (R10)
    EXPECT_NE(sourceA, sourceB);
    EXPECT_EQ(vaultwriter::keyRoutineSource(vaultwriter::generateKeyRoutine(contextA, keys, {})), sourceA);
    // (an interpreter of the operations the C++ is written from: the generated file is compiled
    // only by a Compile build)
    for (const auto& [routine, context, source] : {std::tuple{&a, contextA, &sourceA}, std::tuple{&b, contextB, &sourceB}}) {
        for (size_t e = 0; e < keys.size(); e++) {
            std::array<uint8_t, 32> rebuilt = vaultwriter::runEntry(routine->entries[e]);
            const jb::CipherKey mask = jb::vaultMask(context, jb::CertificateDigest{});
            for (size_t j = 0; j < 32; j++) rebuilt[j] = static_cast<uint8_t>(rebuilt[j] ^ mask[j]);
            EXPECT_EQ(rebuilt, keys[e].key) << e;
            EXPECT_EQ(routine->entries[e].keyId, jb::ownKeyId(keys[e].key));
            // the key, the shares and what they XOR to are no constant of the source
            std::vector<std::array<uint8_t, 32>> secrets = {keys[e].key, vaultwriter::runEntry(routine->entries[e])};
            for (const vaultwriter::RoutineShare& share : routine->entries[e].shares) secrets.push_back(vaultwriter::runShare(share));
            for (const std::array<uint8_t, 32>& secret : secrets) {
                EXPECT_FALSE(holds(*source, hexOf(secret.data(), secret.size())));
                std::string listed;
                for (size_t j = 0; j < 4; j++) {
                    char text[8];
                    std::snprintf(text, sizeof(text), "0x%02xu", secret[j]);
                    listed += std::string(j ? ", " : "") + text;
                }
                EXPECT_FALSE(holds(*source, listed));
                std::vector<uint8_t> sourceBytes(source->begin(), source->end());
                EXPECT_FALSE(holds(sourceBytes, secret.data(), 32));
            }
        }
    }
    EXPECT_TRUE(holds(sourceA, "setCompiledKeyRoutine")) << sourceA.substr(0, 400);
    EXPECT_TRUE(holds(sourceA, "volatile uint8_t s0[32];"));
}

// ---------------------------------------------------------------- packs, catalog, Lua (R50 to R55, R65)

TEST(ProtectedPack, EncryptedPackOpensWithTheVaultAndHidesItsPaths) {
    jasperengine::test::TestTempDir dir("protected-pack");
    const BundleContentKey key = makeKey(10);
    const jb::VaultContext context = makeContext(1234, key);
    const fs::path file = dir.path() / "content.jpak";
    std::string error;
    ASSERT_TRUE(writeEncryptedPack(file, key, {{"game.json", "{\"markerGameName\": 1}"}, {"lua/markerScript.lua", "return 'markerString'"}},
                                   vaultwriter::encodeKeyBlock(context, {key}, {}), error))
        << error;
    const std::vector<uint8_t> bytes = fileBytes(file);
    for (const std::string marker : {"markerGameName", "markerScript", "markerString", "game.json"})
        EXPECT_FALSE(holds(bytes, reinterpret_cast<const uint8_t*>(marker.data()), marker.size())) << marker;
    EXPECT_FALSE(holds(bytes, key.key.data(), key.key.size()));

    jb::BundlePack pack;
    ASSERT_EQ(pack.openFile(file, &error), jb::PackStatus::Ok) << error;
    EXPECT_TRUE(pack.isLocked());
    EXPECT_TRUE(pack.entries().empty());
    std::vector<uint8_t> block;
    ASSERT_TRUE(pack.clearBlock(block));
    jb::ContentKeyVault vault;
    ASSERT_TRUE(vault.loadBlock(context, block, jb::CertificateDigest{}, error)) << error;
    // a wrong key is refused before anything is read
    EXPECT_EQ(pack.unlock(jb::makeContentCipher(makeKey(11).key), &error), jb::PackStatus::WrongKey);
    ASSERT_EQ(pack.unlock(vault.projectCipher(pack.envelope().keyId), &error), jb::PackStatus::Ok) << error;
    std::vector<uint8_t> read;
    ASSERT_TRUE(pack.read("lua/markerScript.lua", read, &error)) << error;
    EXPECT_EQ(std::string(read.begin(), read.end()), "return 'markerString'");

    // the same input, key and stamp: the same bytes (R10, R51)
    const fs::path again = dir.path() / "again.jpak";
    ASSERT_TRUE(writeEncryptedPack(again, key, {{"game.json", "{\"markerGameName\": 1}"}, {"lua/markerScript.lua", "return 'markerString'"}},
                                   vaultwriter::encodeKeyBlock(context, {key}, {}), error));
    EXPECT_EQ(fileBytes(again), bytes);
    // a clear block goes only into an unsigned pack
    BundlePackOptions signedOptions;
    signedOptions.clearBlock = {1, 2, 3};
    signedOptions.sign = [](const Sha256::Digest&, jb::PackSignature&, std::string&) { return true; };
    BundlePackWriter refused(signedOptions);
    BundlePackStats stats;
    EXPECT_FALSE(refused.write(dir.path() / "refused.jpak", stats, error));
}

TEST(ProtectedPack, CatalogIsEncryptedWithTheContentKeyAndSigned) {
    const BundleContentKey key = makeKey(12);
    BundleSigningKey signing;
    for (size_t i = 0; i < signing.seed.size(); i++) signing.seed[i] = static_cast<uint8_t>(i + 3);
    signing.publicKey = jb::ed25519PublicKey(signing.seed);
    jb::BundleCatalog catalog;
    catalog.platform = "linux";
    jb::CatalogEntry entry;
    entry.name = "markerBundleName";
    entry.stamp = 7;
    entry.file = "markerBundleName-linux.jbundle";
    entry.data["markerDataKey"] = "markerDataValue";
    catalog.entries.push_back(entry);
    const std::vector<uint8_t> file = bundles::encodeSignedCatalog(catalog, signing, &key.key);
    for (const std::string marker : {"markerBundleName", "markerDataKey", "markerDataValue"})
        EXPECT_FALSE(holds(file, reinterpret_cast<const uint8_t*>(marker.data()), marker.size())) << marker;
    EXPECT_EQ(bundles::encodeSignedCatalog(catalog, signing, &key.key), file);

    jb::CatalogReadOptions options;
    options.publicKeys = {signing.publicKey};
    EXPECT_EQ(jb::readCatalogFile(file, options).status, jb::CatalogFileStatus::Locked);
    const std::shared_ptr<const jb::PackCipher> cipher = jb::makeContentCipher(key.key);
    options.cipher = cipher.get();
    const jb::CatalogReadResult read = jb::readCatalogFile(file, options);
    ASSERT_TRUE(read.ok()) << read.error;
    ASSERT_EQ(read.catalog.entries.size(), 1u);
    EXPECT_EQ(read.catalog.entries[0].name, "markerBundleName");
    // signed always: a changed byte is refused before it is decrypted
    std::vector<uint8_t> changed = file;
    changed.back() ^= 1;
    EXPECT_EQ(jb::readCatalogFile(changed, options).status, jb::CatalogFileStatus::BadSignature);
    // without Protect Content: signed, clear, as before
    jb::CatalogReadOptions clear;
    clear.publicKeys = {signing.publicKey};
    EXPECT_TRUE(jb::readCatalogFile(bundles::encodeSignedCatalog(catalog, signing), clear).ok());
}

TEST(ProtectedLua, TreeCompilesToBytecodeThatKeepsPathAndLine) {
    for (const bool strip : {false, true}) {
        jasperengine::test::TestTempDir dir("protected-lua");
        const fs::path lua = dir.path() / "lua";
        writeText(lua / "games" / "Mini.lua", "-- markerComment\nlocal markerLocal = 'markerString'\n\nerror('boom ' .. markerLocal)\n");
        writeText(lua / "data" / "level.json", "{\"markerJson\": 1}");
        std::string error;
        ASSERT_TRUE(compileLuaTree(lua, strip, error)) << error;
        const std::string chunk = fileText(lua / "games" / "Mini.lua");
        EXPECT_EQ(chunk.rfind("\x1bLua", 0), 0u);
        EXPECT_FALSE(holds(chunk, "markerComment"));
        EXPECT_FALSE(holds(chunk, "markerLocal"));
        // files under the Lua root that are not Lua stay as they are
        EXPECT_EQ(fileText(lua / "data" / "level.json"), "{\"markerJson\": 1}");
        const std::string message = chunkError(chunk);
        if (strip) {
            EXPECT_FALSE(holds(message, "games/Mini.lua:4:")) << message;
        } else {
            EXPECT_TRUE(holds(message, "games/Mini.lua:4: boom markerString")) << message;
        }
    }
    // a script that does not compile fails with its path and line
    jasperengine::test::TestTempDir broken("protected-lua-broken");
    writeText(broken.path() / "Menu.lua", "local a = 1\nlocal b = = 2\n");
    std::string error;
    EXPECT_FALSE(compileLuaTree(broken.path(), false, error));
    EXPECT_TRUE(holds(error, "Menu.lua:2:")) << error;
}

TEST(ContentKeys, CertificateDigestsParseWithColons) {
    std::vector<jb::CertificateDigest> digests;
    std::string error;
    const std::string hex(64, 'a');
    std::string colons;
    for (size_t i = 0; i < 64; i += 2) colons += (i ? ":" : "") + std::string("AB");
    ASSERT_TRUE(parseCertificateDigests({hex, colons, hex}, digests, error)) << error;
    ASSERT_EQ(digests.size(), 2u);
    EXPECT_EQ(digests[1][0], 0xab);
    EXPECT_FALSE(parseCertificateDigests({"not a digest"}, digests, error));
    EXPECT_TRUE(holds(error, "Play Console")) << error;
}

// ---------------------------------------------------------------- R63: what decrypting adds to a read

TEST(ProtectedPack, DecryptOnReadOverheadIsReported) {
    jasperengine::test::TestTempDir dir("protected-bench");
    const BundleContentKey key = makeKey(13);
    // incompressible (a key stream), so the entry is stored and every byte is decrypted
    std::vector<uint8_t> noise(4u << 20, 0);
    std::array<uint8_t, 24> noiseNonce{};
    jb::makeContentCipher(makeKey(14).key)->apply(noiseNonce, 0, noise);
    const std::string payload(noise.begin(), noise.end());
    std::string error;
    ASSERT_TRUE(writeEncryptedPack(dir.path() / "encrypted.jpak", key, {{"assets/big.bin", payload}}, {}, error)) << error;
    BundlePackOptions clearOptions;
    clearOptions.compressionLevel = 1;
    BundlePackWriter clearWriter(clearOptions);
    BundlePackInput input;
    input.path = "assets/big.bin";
    input.bytes.assign(payload.begin(), payload.end());
    std::vector<BundlePackInput> inputs;
    inputs.push_back(std::move(input));
    BundlePackStats stats;
    ASSERT_TRUE(clearWriter.add(std::move(inputs), error) && clearWriter.write(dir.path() / "clear.jpak", stats, error)) << error;

    auto timeReads = [&](const fs::path& file, bool encrypted) {
        jb::BundlePack pack;
        EXPECT_EQ(pack.openFile(file, &error), jb::PackStatus::Ok) << error;
        if (encrypted) {
            EXPECT_EQ(pack.unlock(jb::makeContentCipher(key.key), &error), jb::PackStatus::Ok) << error;
        }
        std::vector<uint8_t> out;
        double best = 1e9;
        for (int round = 0; round < 5; round++) {
            const auto start = std::chrono::steady_clock::now();
            EXPECT_TRUE(pack.read("assets/big.bin", out, &error)) << error;
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        EXPECT_EQ(out.size(), payload.size());
        return best;
    };
    const double clearMs = timeReads(dir.path() / "clear.jpak", false);
    const double encryptedMs = timeReads(dir.path() / "encrypted.jpak", true);
    const double megabytes = static_cast<double>(payload.size()) / (1024.0 * 1024.0);
    std::printf("[bench] protected read: 4 MiB in %.1f ms clear, %.1f ms encrypted (+%.1f ms, cipher %.0f MB/s)\n", clearMs, encryptedMs,
                encryptedMs - clearMs, megabytes / std::max(0.001, (encryptedMs - clearMs) / 1000.0));
    const double slack = editor::test::perfSlack();
    // R63's bound is on a real read (R36's, which decompresses and hashes too); this one is the
    // cipher's share alone on a stored entry, held to the measured speed with room
    if (slack > 0.0) {
        EXPECT_LT(encryptedMs - clearMs, megabytes / 300.0 * 1000.0 * slack);
    }
}

}
