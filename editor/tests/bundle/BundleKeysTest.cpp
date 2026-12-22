// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The project's bundle signing keys (docs/specs/content-bundles.md R27, R45, D21, D32): the public key
// list round trips with the keys it does not know, Create Key writes the secret outside the project
// (owner-only), rotation keeps the older seeds, and each way the secret cannot be used names its fix.

#include <gtest/gtest.h>

#include "bundle/BundleKeys.h"
#include "bundle/BundleSigning.h"
#include "support/PosixCompat.h"
#include "support/TestTempDir.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace BundleKeysTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;

namespace fs = std::filesystem;

namespace {

    std::string fileText(const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // the secret file through JASPER_BUNDLE_SIGNING_KEY (no per-user setting is written), unset after
    struct SecretVariable {
        explicit SecretVariable(const fs::path& file) { setenv(bundlekeys::ENVIRONMENT, file.string().c_str(), 1); }
        ~SecretVariable() { unsetenv(bundlekeys::ENVIRONMENT); }
        SecretVariable(const SecretVariable&) = delete;
        SecretVariable& operator=(const SecretVariable&) = delete;
    };

    struct KeyProject {
        jasperengine::test::TestTempDir project{"bundle-keys-project"};
        jasperengine::test::TestTempDir secrets{"bundle-keys-secrets"};
    };

}

TEST(BundleKeysTest, PublicKeyListRoundTripsWithUnknownKeys) {
    const std::string text =
        "formatVersion: 1\n"
        "signing: \"e83a3b0c0d1e5a76\"\n"
        "keys:\n"
        "  - id: \"e83a3b0c0d1e5a76\"\n"
        "    publicKey: 0000000000000000000000000000000000000000000000000000000000000000\n"
        "    created: \"2026-12-10T00:00:00Z\"\n"
        "    comment: kept\n"
        "future: {a: 1}\n";
    BundleSigningFile file;
    std::string error;
    // the id is the key's: a file whose id does not match is refused
    EXPECT_FALSE(bundlekeys::parse(text, file, error));
    EXPECT_NE(error.find("does not match"), std::string::npos) << error;

    jasperengine::bundle::Ed25519PublicKey zero{};
    const std::string id = bundlekeys::keyIdText(zero);
    std::string fixed = text;
    for (size_t at = fixed.find("e83a3b0c0d1e5a76"); at != std::string::npos; at = fixed.find("e83a3b0c0d1e5a76")) fixed.replace(at, 16, id);
    ASSERT_TRUE(bundlekeys::parse(fixed, file, error)) << error;
    ASSERT_EQ(file.keys.size(), 1u);
    ASSERT_NE(file.signingKey(), nullptr);
    EXPECT_EQ(file.signingKey()->created, "2026-12-10T00:00:00Z");
    const std::string encoded = bundlekeys::encode(file);
    EXPECT_NE(encoded.find("comment: kept"), std::string::npos) << encoded;
    EXPECT_NE(encoded.find("future"), std::string::npos) << encoded;
    BundleSigningFile again;
    ASSERT_TRUE(bundlekeys::parse(encoded, again, error)) << error;
    EXPECT_EQ(bundlekeys::encode(again), encoded);

    // a newer format is refused, naming the fix
    EXPECT_FALSE(bundlekeys::parse("formatVersion: 2\nkeys: []\n", file, error));
    EXPECT_NE(error.find("newer editor"), std::string::npos) << error;
}

TEST(BundleKeysTest, CreateKeyListsItAndSignsWithIt) {
    KeyProject dirs;
    const fs::path secret = dirs.secrets.path() / "game.jbkey";
    SecretVariable variable(secret);
    EXPECT_FALSE(bundlekeys::hasSigningKey(dirs.project.path()));

    BundleKeyInfo created;
    fs::path writtenTo;
    std::string error;
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), created, writtenTo, error)) << error;
    EXPECT_EQ(writtenTo, fs::absolute(secret).lexically_normal());
    EXPECT_TRUE(bundlekeys::hasSigningKey(dirs.project.path()));
    EXPECT_TRUE(fs::is_regular_file(bundlekeys::publicKeysFile(dirs.project.path())));
    const std::vector<BundleKeyInfo> listed = bundlekeys::list(dirs.project.path());
    ASSERT_EQ(listed.size(), 1u);
    EXPECT_EQ(listed[0].id, created.id);
    EXPECT_TRUE(listed[0].signing);
    EXPECT_EQ(listed[0].fingerprint.rfind("SHA256:", 0), 0u);
    // the secret is in no file of the project, and only its owner reads it
    EXPECT_EQ(fileText(bundlekeys::publicKeysFile(dirs.project.path())).find("seed"), std::string::npos);
#ifndef _WIN32
    const fs::perms perms = fs::status(secret).permissions();
    EXPECT_EQ(perms & (fs::perms::group_all | fs::perms::others_all), fs::perms::none);
#endif

    BundleSigningKey key;
    ASSERT_TRUE(bundlekeys::loadSigningKey(dirs.project.path(), key, error)) << error;
    EXPECT_EQ(key.id, created.id);
    EXPECT_EQ(jasperengine::bundle::ed25519PublicKey(key.seed), key.publicKey);
    EXPECT_EQ(bundlekeys::publicKeys(dirs.project.path()), (std::vector<jasperengine::bundle::Ed25519PublicKey>{key.publicKey}));
}

TEST(BundleKeysTest, RotationKeepsTheOlderKeyListedAndItsSeed) {
    KeyProject dirs;
    const fs::path secret = dirs.secrets.path() / "game.jbkey";
    SecretVariable variable(secret);
    BundleKeyInfo first, second;
    fs::path writtenTo;
    std::string error;
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), first, writtenTo, error)) << error;
    ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), second, writtenTo, error)) << error;
    ASSERT_NE(first.id, second.id);
    const std::vector<BundleKeyInfo> listed = bundlekeys::list(dirs.project.path());
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_FALSE(listed[0].signing);
    EXPECT_TRUE(listed[1].signing);
    EXPECT_NE(fileText(secret).find(first.id), std::string::npos);
    BundleSigningKey key;
    ASSERT_TRUE(bundlekeys::loadSigningKey(dirs.project.path(), key, error)) << error;
    EXPECT_EQ(key.id, second.id);

    // Remove drops a key from later builds; the signing one stays until another signs
    EXPECT_FALSE(bundlekeys::removePublicKey(dirs.project.path(), second.id, error));
    EXPECT_NE(error.find("create a new key first"), std::string::npos) << error;
    ASSERT_TRUE(bundlekeys::removePublicKey(dirs.project.path(), first.id, error)) << error;
    EXPECT_EQ(bundlekeys::list(dirs.project.path()).size(), 1u);
}

TEST(BundleKeysTest, EachUnusableSecretNamesItsFix) {
    KeyProject dirs;
    BundleSigningKey key;
    std::string error;
    // no key at all
    EXPECT_FALSE(bundlekeys::loadSigningKey(dirs.project.path(), key, error));
    EXPECT_NE(error.find("has no bundle signing key"), std::string::npos) << error;
    EXPECT_NE(error.find("create-key"), std::string::npos) << error;

    BundleKeyInfo created;
    fs::path writtenTo;
    {
        SecretVariable variable(dirs.secrets.path() / "game.jbkey");
        ASSERT_TRUE(bundlekeys::createKey(dirs.project.path(), fs::path(), created, writtenTo, error)) << error;
    }
    // the secret file is gone
    {
        SecretVariable variable(dirs.secrets.path() / "elsewhere.jbkey");
        EXPECT_FALSE(bundlekeys::loadSigningKey(dirs.project.path(), key, error));
        EXPECT_NE(error.find("does not exist"), std::string::npos) << error;
        EXPECT_NE(error.find(bundlekeys::ENVIRONMENT), std::string::npos) << error;
    }
    // it holds another project's key
    {
        jasperengine::test::TestTempDir other{"bundle-keys-other"};
        SecretVariable variable(dirs.secrets.path() / "other.jbkey");
        ASSERT_TRUE(bundlekeys::createKey(other.path(), fs::path(), created, writtenTo, error)) << error;
        EXPECT_FALSE(bundlekeys::loadSigningKey(dirs.project.path(), key, error));
        EXPECT_NE(error.find("holds no key matching"), std::string::npos) << error;
    }
    // it is not a key file
    {
        const fs::path junk = dirs.secrets.path() / "junk.jbkey";
        std::ofstream(junk) << "{}";
        SecretVariable variable(junk);
        EXPECT_FALSE(bundlekeys::loadSigningKey(dirs.project.path(), key, error));
        EXPECT_NE(error.find("is not a JasperEngine bundle key file"), std::string::npos) << error;
    }
    // and Create Key never writes the secret into the project
    {
        SecretVariable variable(dirs.project.path() / "keys" / "game.jbkey");
        EXPECT_FALSE(bundlekeys::createKey(dirs.project.path(), fs::path(), created, writtenTo, error));
        EXPECT_NE(error.find("inside the project"), std::string::npos) << error;
        EXPECT_FALSE(fs::exists(dirs.project.path() / "keys" / "game.jbkey"));
    }
}

}
