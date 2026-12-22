// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The signing certificates of an APK, read from its APK Signing Block (docs/specs/content-bundles.md
// R61): APKs signed by apksigner (fixtures/apk/, made by make_fixtures.sh there) against the
// certificate digests keytool computed, and malformed copies of them, which must fail with a
// message and never read outside the file.

#include <gtest/gtest.h>

#include "bundle/ApkSignature.h"
#include "TempDir.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ApkSignatureTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;
namespace fs = std::filesystem;

namespace {

    constexpr uint32_t schemeV2 = 0x7109871a;
    constexpr uint32_t schemeV3 = 0xf05368c0;
    constexpr uint32_t schemeV31 = 0x1b93ad61;

    fs::path fixture(const std::string& name) {
        return fs::path(JASPER_TEST_REPO_DIR) / "engine/tests/core/fixtures/apk" / name;
    }

    std::string readAll(const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream out;
        out << in.rdbuf();
        return out.str();
    }

    std::string hex(const std::array<uint8_t, 32>& digest) {
        static const char digits[] = "0123456789abcdef";
        std::string out;
        for (uint8_t byte : digest) {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        return out;
    }

    // expected-digests.txt: "<key> <sha256 of its certificate>" per line, from keytool
    std::map<std::string, std::string> expectedDigests() {
        std::map<std::string, std::string> digests;
        std::istringstream lines(readAll(fixture("expected-digests.txt")));
        std::string key;
        std::string digest;
        while (lines >> key >> digest) {
            digests[key] = digest;
        }
        return digests;
    }

    std::vector<std::string> digestsOf(const fs::path& apk, std::string* error = nullptr) {
        std::vector<std::array<uint8_t, 32>> digests;
        std::vector<std::string> out;
        if (!apkSigningCertificateDigests(apk, digests, error)) {
            out.push_back("failed");
            return out;
        }
        for (const auto& digest : digests) {
            out.push_back(hex(digest));
        }
        return out;
    }

    uint32_t le32(const std::string& bytes, size_t at) {
        uint32_t value = 0;
        std::memcpy(&value, bytes.data() + at, 4);
        return value;
    }

    void put32(std::string& bytes, size_t at, uint32_t value) {
        std::memcpy(bytes.data() + at, &value, 4);
    }

    void put64(std::string& bytes, size_t at, uint64_t value) {
        std::memcpy(bytes.data() + at, &value, 8);
    }

    // Where things are in a fixture, found independently of the reader (little-endian hosts)
    struct Layout {
        size_t eocd = 0;
        size_t centralDirectory = 0;
        size_t blockStart = 0;
        size_t footer = 0;
        size_t v2Pair = 0;     // the v2 entry's uint64 length
    };

    Layout layoutOf(const std::string& apk) {
        Layout layout;
        layout.eocd = apk.rfind(std::string("PK\x05\x06", 4));
        layout.centralDirectory = le32(apk, layout.eocd + 16);
        layout.footer = layout.centralDirectory - 24;
        uint64_t blockSize = 0;
        std::memcpy(&blockSize, apk.data() + layout.footer, 8);
        layout.blockStart = layout.centralDirectory - static_cast<size_t>(blockSize) - 8;
        size_t at = layout.blockStart + 8;
        while (at < layout.footer) {
            uint64_t length = 0;
            std::memcpy(&length, apk.data() + at, 8);
            if (le32(apk, at + 8) == schemeV2) {
                layout.v2Pair = at;
            }
            at += static_cast<size_t>(length) + 8;
        }
        return layout;
    }

    // a changed copy of a fixture: false with a message containing `expected`
    void expectRefused(const test::TempDir& dir, const std::string& bytes, const std::string& expected, const char* what) {
        const fs::path path = dir.write("changed.apk", bytes);
        std::vector<ApkSigner> signers;
        std::string error;
        EXPECT_FALSE(apkSigners(path, signers, &error)) << what;
        EXPECT_TRUE(signers.empty()) << what;
        EXPECT_NE(error.find(expected), std::string::npos) << what << ": " << error;
    }

}

TEST(ApkSignature, ReadsTheCertificateOfEachScheme) {
    const std::map<std::string, std::string> keys = expectedDigests();
    ASSERT_EQ(keys.size(), 2u);
    const std::string a = keys.at("a");
    const std::string b = keys.at("b");
    ASSERT_NE(a, b);

    EXPECT_EQ(digestsOf(fixture("v2-only.apk")), std::vector<std::string>{a});
    EXPECT_EQ(digestsOf(fixture("v2-v3.apk")), std::vector<std::string>{b});
    // key a rotated to key b from API 33: v2 and v3 by a, v3.1 by b
    EXPECT_EQ(digestsOf(fixture("rotated.apk")), (std::vector<std::string>{a, b}));

    std::vector<ApkSigner> signers;
    std::string error;
    ASSERT_TRUE(apkSigners(fixture("v2-v3.apk"), signers, &error)) << error;
    ASSERT_EQ(signers.size(), 2u);
    EXPECT_EQ(signers[0].scheme, schemeV2);
    EXPECT_EQ(signers[1].scheme, schemeV3);
    EXPECT_LE(signers[1].minSdk, 24u);
    EXPECT_GE(signers[1].maxSdk, 33u);
}

TEST(ApkSignature, PicksTheSignerAndroidVerifiesOnEachApiLevel) {
    const std::map<std::string, std::string> keys = expectedDigests();
    std::vector<ApkSigner> signers;
    std::string error;
    ASSERT_TRUE(apkSigners(fixture("rotated.apk"), signers, &error)) << error;
    ASSERT_EQ(signers.size(), 3u);
    EXPECT_EQ(signers[0].scheme, schemeV2);
    EXPECT_EQ(signers[1].scheme, schemeV3);
    EXPECT_EQ(signers[2].scheme, schemeV31);
    EXPECT_EQ(signers[2].minSdk, 33u);

    for (const auto& [api, key, scheme] : {std::tuple{36u, "b", schemeV31}, std::tuple{33u, "b", schemeV31},
                                           std::tuple{32u, "a", schemeV3}, std::tuple{28u, "a", schemeV3},
                                           std::tuple{27u, "a", schemeV2}, std::tuple{24u, "a", schemeV2}}) {
        const ApkSigner* signer = apkSignerForApiLevel(signers, api);
        ASSERT_NE(signer, nullptr) << api;
        EXPECT_EQ(signer->scheme, scheme) << api;
        EXPECT_EQ(hex(signer->certificateSha256), keys.at(key)) << api;
    }
    EXPECT_EQ(apkSignerForApiLevel({}, 33), nullptr);
}

TEST(ApkSignature, RefusesApksWithoutASigningBlock) {
    std::string error;
    EXPECT_EQ(digestsOf(fixture("v1-only.apk"), &error), std::vector<std::string>{"failed"});
    EXPECT_NE(error.find("no APK Signing Block"), std::string::npos) << error;

    error.clear();
    EXPECT_EQ(digestsOf(fixture("missing.apk"), &error), std::vector<std::string>{"failed"});
    EXPECT_NE(error.find("cannot read"), std::string::npos) << error;

    test::TempDir dir;
    for (const std::string& bytes : {std::string(), std::string(21, 'x'), std::string(5000, '\0'), std::string("PK\x05\x06", 4)}) {
        error.clear();
        EXPECT_EQ(digestsOf(dir.write("notzip.apk", bytes), &error), std::vector<std::string>{"failed"}) << bytes.size();
        EXPECT_FALSE(error.empty());
    }
}

TEST(ApkSignature, RefusesMalformedBlocks) {
    test::TempDir dir;
    const std::string apk = readAll(fixture("v2-only.apk"));
    const Layout layout = layoutOf(apk);
    ASSERT_NE(layout.eocd, std::string::npos);
    ASSERT_EQ(apk.compare(layout.footer + 8, 16, "APK Sig Block 42"), 0);
    ASSERT_NE(layout.v2Pair, 0u);

    std::string bytes = apk;
    bytes[layout.footer + 8 + 15] = '3';
    expectRefused(dir, bytes, "no APK Signing Block", "wrong magic");

    bytes = apk;
    put32(bytes, layout.eocd + 16, static_cast<uint32_t>(apk.size()));
    expectRefused(dir, bytes, "outside the file", "Central Directory past the end");

    bytes = apk;
    put32(bytes, layout.eocd + 12, 0xfffffff0u);
    expectRefused(dir, bytes, "outside the file", "Central Directory size past the end");

    bytes = apk;
    put64(bytes, layout.footer, layout.centralDirectory);
    expectRefused(dir, bytes, "out of range", "block size past the start of the file");

    bytes = apk;
    put64(bytes, layout.footer, uint64_t(1) << 62);
    expectRefused(dir, bytes, "out of range", "block size beyond any file");

    bytes = apk;
    put64(bytes, layout.blockStart, 8);
    expectRefused(dir, bytes, "sizes differ", "the two block sizes");

    bytes = apk;
    put64(bytes, layout.v2Pair, layout.footer - layout.v2Pair);
    expectRefused(dir, bytes, "overruns the block", "a pair past the block");

    bytes = apk;
    put64(bytes, layout.v2Pair, 3);
    expectRefused(dir, bytes, "overruns the block", "a pair too short for its id");

    // inside the v2 value: signer list, signer, signed data, digests, certificates, certificate
    const size_t value = layout.v2Pair + 12;
    const size_t signer = value + 4;
    const size_t signedData = signer + 4;
    const size_t digests = signedData + 4;
    const size_t certificates = digests + 4 + le32(apk, digests);
    const size_t certificate = certificates + 4;
    for (const auto& [at, what] : {std::pair{value, "signer list"}, std::pair{signer, "signer"},
                                   std::pair{signedData, "signed data"}, std::pair{digests, "digests"},
                                   std::pair{certificates, "certificates"}, std::pair{certificate, "certificate"}}) {
        for (uint32_t length : {0xffffffffu, 0x7fffffffu}) {
            bytes = apk;
            put32(bytes, at, length);
            expectRefused(dir, bytes, "v2 block is malformed", what);
        }
    }
    // one byte past what holds it (the others are followed by more fields of their holder, so a
    // byte more can still parse)
    for (const auto& [at, what] : {std::pair{value, "signer list"}, std::pair{signer, "the only signer"},
                                   std::pair{certificate, "the only certificate"}}) {
        bytes = apk;
        put32(bytes, at, le32(apk, at) + 1);
        expectRefused(dir, bytes, "v2 block is malformed", what);
    }
    bytes = apk;
    put32(bytes, certificate, 0);
    expectRefused(dir, bytes, "no certificate", "an empty certificate");
}

TEST(ApkSignature, SurvivesTruncatedAndCorruptedFiles) {
    test::TempDir dir;
    for (const char* name : {"v2-only.apk", "rotated.apk"}) {
        const std::string apk = readAll(fixture(name));
        const Layout layout = layoutOf(apk);
        // every prefix (no End of Central Directory left), and the file with its signing block cut
        // short while the record still points past it
        for (size_t size = 0; size < apk.size(); size += 37) {
            expectRefused(dir, apk.substr(0, size), "", name);
            if (size > layout.blockStart && size < layout.centralDirectory) {
                expectRefused(dir, apk.substr(0, size) + apk.substr(layout.eocd), "", name);
            }
        }
        // random bytes changed inside the signing block: either signers or a message, never a
        // read outside the buffers (the sanitizer builds catch one)
        std::mt19937 random(61);
        for (int round = 0; round < 300; round++) {
            std::string bytes = apk;
            for (int flips = 0; flips < 1 + round % 4; flips++) {
                const size_t at = layout.blockStart + random() % (layout.centralDirectory - layout.blockStart);
                bytes[at] = static_cast<char>(random());
            }
            const fs::path path = dir.write("fuzzed.apk", bytes);
            std::vector<ApkSigner> signers;
            std::string error;
            if (apkSigners(path, signers, &error)) {
                EXPECT_FALSE(signers.empty()) << name << " round " << round;
            } else {
                EXPECT_FALSE(error.empty()) << name << " round " << round;
            }
        }
    }
}

// #1401: a protected game bound its key to the first base.apk mapped into it. Once a WebView or
// Play services' Cronet maps its own package's APK first (seen on an API 36 device: "WebView, GMS,
// own"), the certificate was theirs and the content pack did not open. The game's APK is the
// base.apk of the directory its own code was installed in, and no other.
TEST(ApkSignature, ChoosesThisAppsBaseApkAmongTheMappedOnes) {
    const std::string own = "/data/app/~~Q1w2e3r4t5==/com.example.game-Zx9y8w7v6u==";
    const std::string gms = "/data/app/~~G0og1eP1ay==/com.google.android.gms-Pl4ySvc5==";
    const std::string webview = "/data/app/~~W3bV1ew0==/com.google.android.webview-Vi3wAb==";
    const auto mapped = [](const std::string& path) {
        return "7a1c200000-7a1c3f0000 r--p 00000000 fd:05 81234                      " + path + "\n";
    };
    // what the maps hold around an APK besides its mapping: the code Android compiled from it, a
    // dex extracted from it (an anonymous mapping naming its path), the process's own anonymous pages
    const auto around = [&](const std::string& install) {
        return mapped(install + "/oat/arm64/base.odex") + mapped(install + "/oat/arm64/base.vdex") +
               "7a1d000000-7a1d100000 r--p 00000000 00:00 0                          [anon:dalvik-classes.dex extracted in memory from " +
               install + "/base.apk]\n" + "7ffd000000-7ffd021000 rw-p 00000000 00:00 0                          [stack]\n";
    };
    const std::string extracted = own + "/lib/arm64/libjasperengine.so";
    const std::string inBase = own + "/base.apk!/lib/arm64-v8a/libjasperengine.so";
    const std::string inSplit = own + "/split_config.arm64_v8a.apk!/lib/arm64-v8a/libjasperengine.so";

    struct Case {
        const char* what;
        std::string maps;
        std::string ownCode;
        std::string expected;
    };
    const std::vector<Case> cases = {
        {"only this app's", mapped(inBase.substr(0, inBase.find('!'))) + around(own), inBase, own + "/base.apk"},
        {"Play services' (Cronet) first", mapped(gms + "/base.apk") + around(gms) + mapped(own + "/base.apk") + around(own), inBase,
         own + "/base.apk"},
        {"WebView's, then Play services', then this app's",
         mapped(webview + "/base.apk") + around(webview) + mapped(gms + "/base.apk") + mapped(own + "/base.apk") + around(own), inBase,
         own + "/base.apk"},
        {"libraries Android extracted", mapped(gms + "/base.apk") + mapped(own + "/base.apk") + mapped(extracted), extracted,
         own + "/base.apk"},
        {"libraries in the ABI split of an App Bundle",
         mapped(webview + "/base.apk") + mapped(own + "/base.apk") + mapped(own + "/split_config.arm64_v8a.apk"), inSplit,
         own + "/base.apk"},
        // the layout before Android 11 (no "~~" directory), a package whose name starts with this
        // one's mapped first: the directory is compared whole, not as a prefix
        {"a look-alike package first",
         mapped("/data/app/com.example.gamex-1/base.apk") + mapped("/data/app/com.example.game-1/base.apk"),
         "/data/app/com.example.game-1/lib/arm64/libjasperengine.so", "/data/app/com.example.game-1/base.apk"},
        {"adopted storage", mapped(gms + "/base.apk") + mapped("/mnt/expand/0f1e2d3c/app/~~Ab==/com.example.game-Cd==/base.apk"),
         "/mnt/expand/0f1e2d3c/app/~~Ab==/com.example.game-Cd==/base.apk!/lib/x86_64/libjasperengine.so",
         "/mnt/expand/0f1e2d3c/app/~~Ab==/com.example.game-Cd==/base.apk"},
        // fails closed: no certificate (a bound key then does not open), never another package's
        {"this app's base.apk not mapped", mapped(webview + "/base.apk") + mapped(gms + "/base.apk") + around(own), inSplit, ""},
        {"only a look-alike package's", mapped("/data/app/com.example.gamex-1/base.apk"),
         "/data/app/com.example.game-1/lib/arm64/libjasperengine.so", ""},
        {"this app's replaced since it was mapped", mapped(gms + "/base.apk") + mapped(own + "/base.apk (deleted)"), inBase, ""},
        {"no code path (dladdr failed)", mapped(gms + "/base.apk") + mapped(own + "/base.apk"), "", ""},
        {"a code path of neither form", mapped(gms + "/base.apk") + mapped(own + "/base.apk"), own + "/libjasperengine.so", ""},
        {"a relative code path", mapped("/base.apk") + mapped("lib/base.apk"), "lib/arm64/libjasperengine.so", ""},
    };
    for (const Case& c : cases) {
        EXPECT_EQ(installedApkPath(c.maps, c.ownCode), c.expected) << c.what;
    }
}

}
