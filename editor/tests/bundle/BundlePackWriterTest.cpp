// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "bundle/BundlePack.h"
#include "bundle/BundlePackWriter.h"
#include "util/Sha256.h"
#include "TempDir.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace BundlePackWriterTest_cpp {

using namespace jasperengine;
using jasperengine::bundle::BundlePack;
using jasperengine::bundle::PackCipher;
using jasperengine::bundle::PackEntry;
using jasperengine::bundle::PackMethod;
using jasperengine::bundle::PackNonce;
using jasperengine::bundle::PackSignature;
using jasperengine::bundle::PackStatus;
using jasperengine::editor::BundlePackInput;
using jasperengine::editor::BundlePackOptions;
using jasperengine::editor::BundlePackStats;
using jasperengine::editor::BundlePackWriter;

namespace {

    // a seekable XOR stream standing in for the real cipher
    struct XorCipher : PackCipher {
        explicit XorCipher(uint8_t k) : key(k) {}
        void apply(std::span<const uint8_t, 24> nonce, uint64_t byteOffset, std::span<uint8_t> data) const override {
            for (size_t i = 0; i < data.size(); i++) {
                const uint64_t p = byteOffset + i;
                data[i] ^= static_cast<uint8_t>(key ^ nonce[p % 24] ^ static_cast<uint8_t>(p * 167 + (p >> 9)));
            }
        }
        uint8_t key;
    };

    // deterministic, from the path and the content, as the real derivation is
    PackNonce testNonce(std::string_view path, std::span<const uint8_t, 32> sha) {
        Sha256 hasher;
        hasher.update(path);
        hasher.update(sha.data(), sha.size());
        const Sha256::Digest digest = hasher.finish();
        PackNonce nonce{};
        std::copy(digest.begin(), digest.begin() + nonce.size(), nonce.begin());
        return nonce;
    }

    bool testSign(const Sha256::Digest& digest, PackSignature& signature, std::string&) {
        signature.keyId = {9, 8, 7, 6, 5, 4, 3, 2};
        std::copy(digest.begin(), digest.end(), signature.signature.begin());
        std::copy(digest.begin(), digest.end(), signature.signature.begin() + 32);
        return true;
    }

    std::string patterned(size_t size, uint32_t seed) {
        std::string out(size, '\0');
        uint32_t state = seed;
        for (char& c : out) {
            state = state * 1664525u + 1013904223u;
            c = static_cast<char>(state >> 24);
        }
        return out;
    }

    std::vector<uint8_t> bytesOf(const std::string& text) {
        return std::vector<uint8_t>(text.begin(), text.end());
    }

    std::string readFile(const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    BundlePackOptions encryptedOptions() {
        BundlePackOptions options;
        options.envelope.name = "level2";
        options.envelope.buildStamp = 1765400000;
        options.envelope.platform = "android";
        options.envelope.shaderLanguage = "glsl300es";
        options.envelope.keyId.fill(0x5A);
        options.cipher = std::make_shared<XorCipher>(0xC3);
        options.nonces = testNonce;
        options.sign = testSign;
        return options;
    }

    // a sample bundle: text that compresses, noise that does not, a video read in ranges from a file
    struct Sample {
        test::TempDir dir;
        std::filesystem::path video;
        std::vector<std::pair<std::string, std::string>> files;

        Sample() {
            const std::string videoBytes = std::string(50000, 'v') + patterned(150000, 4);
            video = dir.write("src/intro.av1", videoBytes);
            files = {
                {"assets/images/noise.ktx2", patterned(5000, 1)},
                {"assets/video/intro.av1", videoBytes},
                {"bundle.json", "{\"name\":\"level2\"," + std::string(3000, ' ') + "}"},
                {"lua/main.lua", "-- main\n" + std::string(4000, '-')},
                {"scenes/7.jscn", ""},
            };
        }

        // in an order of its own: the pack must not depend on it
        std::vector<BundlePackInput> inputs(bool reversed) const {
            std::vector<BundlePackInput> out;
            for (const auto& [path, data] : files) {
                BundlePackInput input;
                input.path = path;
                if (path == "assets/video/intro.av1") {
                    input.source = video;
                    input.readInRanges = true;
                } else {
                    input.bytes = bytesOf(data);
                }
                out.push_back(std::move(input));
            }
            if (reversed) std::reverse(out.begin(), out.end());
            return out;
        }
    };

    void expectReadsBack(const std::filesystem::path& path, const Sample& sample, const BundlePackStats& stats,
                         const std::shared_ptr<const PackCipher>& cipher) {
        BundlePack pack;
        std::string error;
        ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
        EXPECT_EQ(pack.signedDigest(), stats.signedDigest);
        ASSERT_EQ(pack.unlock(cipher, &error), PackStatus::Ok) << error;
        ASSERT_EQ(pack.entries().size(), sample.files.size());
        ASSERT_EQ(stats.entries.size(), sample.files.size());
        for (size_t i = 0; i < sample.files.size(); i++) {
            const PackEntry& entry = pack.entries()[i];
            EXPECT_EQ(entry.path, sample.files[i].first);
            EXPECT_EQ(stats.entries[i].path, entry.path);
            EXPECT_EQ(stats.entries[i].storedBytes, entry.storedSize);
            EXPECT_EQ(stats.entries[i].unpackedBytes, entry.unpackedSize);
            EXPECT_EQ(stats.entries[i].method, entry.method);
            EXPECT_EQ(stats.entries[i].sha256, entry.sha256);
            std::vector<uint8_t> out;
            ASSERT_TRUE(pack.read(entry, out, &error)) << entry.path << ": " << error;
            EXPECT_EQ(std::string(out.begin(), out.end()), sample.files[i].second) << entry.path;
        }
        EXPECT_EQ(stats.fileBytes, std::filesystem::file_size(path));
        EXPECT_EQ(Sha256::toHex(stats.fileSha256), sha256Hex(readFile(path)));
    }

}

TEST(BundlePackWriter, SameInputGivesTheSameBytes) {
    Sample sample;
    std::vector<std::string> written;
    for (const bool reversed : {false, true}) {
        BundlePackWriter writer(encryptedOptions());
        std::string error;
        ASSERT_TRUE(writer.add(sample.inputs(reversed), error)) << error;
        BundlePackStats stats;
        const auto path = sample.dir.path() / (reversed ? "b.jbundle" : "a.jbundle");
        ASSERT_TRUE(writer.write(path, stats, error)) << error;
        written.push_back(readFile(path));
    }
    ASSERT_FALSE(written[0].empty());
    EXPECT_TRUE(written[0] == written[1]);
}

TEST(BundlePackWriter, EncryptedSignedPackReadsBackThroughBundlePack) {
    Sample sample;
    const BundlePackOptions options = encryptedOptions();
    BundlePackWriter writer(options);
    std::string error;
    ASSERT_TRUE(writer.add(sample.inputs(true), error)) << error;
    BundlePackStats stats;
    const auto path = sample.dir.path() / "out" / "level2-android.jbundle";
    ASSERT_TRUE(writer.write(path, stats, error)) << error;

    const std::string raw = readFile(path);
    EXPECT_EQ(raw.find("lua/main.lua"), std::string::npos);
    EXPECT_EQ(raw.find("level2\","), std::string::npos);
    expectReadsBack(path, sample, stats, options.cipher);

    BundlePack pack;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    EXPECT_TRUE(pack.isEncrypted());
    EXPECT_EQ(pack.envelope().name, "level2");
    EXPECT_EQ(pack.envelope().buildStamp, 1765400000u);
    EXPECT_EQ(pack.envelope().platform, "android");
    EXPECT_EQ(pack.envelope().shaderLanguage, "glsl300es");
    EXPECT_EQ(pack.envelope().keyId, options.envelope.keyId);
    ASSERT_NE(pack.signature(), nullptr);
    PackSignature expected;
    testSign(pack.signedDigest(), expected, error);
    EXPECT_EQ(pack.signature()->keyId, expected.keyId);
    EXPECT_EQ(pack.signature()->signature, expected.signature);
    EXPECT_EQ(pack.unlock(std::make_shared<XorCipher>(0xC4), &error), PackStatus::WrongKey);
}

TEST(BundlePackWriter, ClearUnsignedPackReadsBackThroughBundlePack) {
    Sample sample;
    BundlePackOptions options;
    options.envelope.platform = "web";
    options.envelope.shaderLanguage = "glsl300es";
    BundlePackWriter writer(options);
    std::string error;
    ASSERT_TRUE(writer.add(sample.inputs(false), error)) << error;
    BundlePackStats stats;
    const auto path = sample.dir.path() / "content.jpak";
    ASSERT_TRUE(writer.write(path, stats, error)) << error;
    expectReadsBack(path, sample, stats, nullptr);
    BundlePack pack;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    EXPECT_FALSE(pack.isEncrypted());
    EXPECT_FALSE(pack.isSigned());
    EXPECT_EQ(pack.envelope().name, "");
}

TEST(BundlePackWriter, CompressesOnlyWhenItSavesFivePercent) {
    test::TempDir dir;
    BundlePackWriter writer(BundlePackOptions{});
    std::string noisy = patterned(20000, 2);
    // about 2% of zeros: compressing saves less than 5%
    std::string mostlyNoise = noisy;
    std::fill(mostlyNoise.begin(), mostlyNoise.begin() + 400, '\0');
    // about 15% of zeros: it saves more
    std::string someZeros = noisy;
    std::fill(someZeros.begin(), someZeros.begin() + 3000, '\0');
    std::vector<BundlePackInput> inputs(4);
    inputs[0] = {"a/noise.bin", {}, bytesOf(noisy), false};
    inputs[1] = {"b/mostly-noise.bin", {}, bytesOf(mostlyNoise), false};
    inputs[2] = {"c/some-zeros.bin", {}, bytesOf(someZeros), false};
    inputs[3] = {"d/text.lua", {}, bytesOf(std::string(10000, 'x')), false};
    std::string error;
    ASSERT_TRUE(writer.add(std::move(inputs), error)) << error;
    const auto entries = writer.entries();
    ASSERT_EQ(entries.size(), 4u);
    EXPECT_EQ(entries[0].method, PackMethod::Stored);
    EXPECT_EQ(entries[0].storedBytes, 20000u);
    EXPECT_EQ(entries[1].method, PackMethod::Stored);
    EXPECT_EQ(entries[2].method, PackMethod::Zstd);
    EXPECT_LE(entries[2].storedBytes * 100, entries[2].unpackedBytes * 95);
    EXPECT_EQ(entries[3].method, PackMethod::Zstd);
    // a clear stored entry's hash is of its bytes
    EXPECT_EQ(Sha256::toHex(entries[0].sha256), sha256Hex(noisy));
}

TEST(BundlePackWriter, ReadInRangesEntriesAreStoredUncompressed) {
    test::TempDir dir;
    const std::string video = std::string(100000, 'v');
    const auto source = dir.write("intro.av1", video);
    BundlePackOptions options = encryptedOptions();
    BundlePackWriter writer(options);
    std::vector<BundlePackInput> inputs(2);
    inputs[0] = {"assets/sound/loop.ogg", {}, bytesOf(std::string(50000, 's')), true};
    inputs[1] = {"assets/video/intro.av1", source, {}, true};
    std::string error;
    ASSERT_TRUE(writer.add(std::move(inputs), error)) << error;
    for (const auto& entry : writer.entries()) {
        EXPECT_EQ(entry.method, PackMethod::Stored) << entry.path;
        EXPECT_EQ(entry.storedBytes, entry.unpackedBytes) << entry.path;
    }
    BundlePackStats stats;
    const auto path = dir.path() / "ranges.jbundle";
    ASSERT_TRUE(writer.write(path, stats, error)) << error;
    BundlePack pack;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    ASSERT_EQ(pack.unlock(options.cipher, &error), PackStatus::Ok) << error;
    std::vector<uint8_t> out(777);
    ASSERT_TRUE(pack.readRange(*pack.find("assets/video/intro.av1"), 98000, out.data(), out.size(), &error)) << error;
    EXPECT_EQ(std::string(out.begin(), out.end()), std::string(777, 'v'));
}

TEST(BundlePackWriter, ASourceChangedBeforeTheWriteFailsIt) {
    test::TempDir dir;
    const auto source = dir.write("intro.av1", std::string(4000, 'a'));
    BundlePackWriter writer(BundlePackOptions{});
    std::vector<BundlePackInput> inputs(1);
    inputs[0] = {"assets/video/intro.av1", source, {}, true};
    std::string error;
    ASSERT_TRUE(writer.add(std::move(inputs), error)) << error;
    dir.write("intro.av1", std::string(3999, 'a') + "b");
    BundlePackStats stats;
    const auto path = dir.path() / "changed.jbundle";
    EXPECT_FALSE(writer.write(path, stats, error));
    EXPECT_NE(error.find("changed"), std::string::npos) << error;
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(BundlePackWriter, RefusesBadInputs) {
    test::TempDir dir;
    std::string error;
    {
        BundlePackWriter writer(BundlePackOptions{});
        std::vector<BundlePackInput> inputs(1);
        inputs[0].path = "a/../b.txt";
        EXPECT_FALSE(writer.add(std::move(inputs), error));
        EXPECT_NE(error.find("a/../b.txt"), std::string::npos) << error;
    }
    {
        BundlePackWriter writer(BundlePackOptions{});
        std::vector<BundlePackInput> inputs(1);
        inputs[0].path = "Logo.png";
        ASSERT_TRUE(writer.add(std::move(inputs), error)) << error;
        std::vector<BundlePackInput> more(1);
        more[0].path = "logo.png";
        EXPECT_FALSE(writer.add(std::move(more), error));
        EXPECT_NE(error.find("case"), std::string::npos) << error;
        EXPECT_EQ(writer.entries().size(), 1u);
    }
    {
        BundlePackWriter writer(BundlePackOptions{});
        std::vector<BundlePackInput> inputs(1);
        inputs[0].path = "missing.bin";
        inputs[0].source = dir.path() / "missing.bin";
        EXPECT_FALSE(writer.add(std::move(inputs), error));
        EXPECT_NE(error.find("missing.bin"), std::string::npos) << error;
        EXPECT_TRUE(writer.entries().empty());
    }
    {
        BundlePackOptions options = encryptedOptions();
        options.nonces = nullptr;
        BundlePackWriter writer(options);
        std::vector<BundlePackInput> inputs(1);
        inputs[0].path = "a.txt";
        EXPECT_FALSE(writer.add(std::move(inputs), error));
        EXPECT_NE(error.find("nonce"), std::string::npos) << error;
    }
    {
        // a nonce source that ignores the path gives two equal files the same nonce
        BundlePackOptions options = encryptedOptions();
        options.nonces = [](std::string_view, std::span<const uint8_t, 32> sha) { return testNonce("", sha); };
        BundlePackWriter writer(options);
        std::vector<BundlePackInput> inputs(2);
        inputs[0] = {"a.txt", {}, bytesOf("same"), false};
        inputs[1] = {"b.txt", {}, bytesOf("same"), false};
        ASSERT_TRUE(writer.add(std::move(inputs), error)) << error;
        BundlePackStats stats;
        EXPECT_FALSE(writer.write(dir.path() / "reused.jbundle", stats, error));
        EXPECT_NE(error.find("same nonce"), std::string::npos) << error;
        EXPECT_FALSE(std::filesystem::exists(dir.path() / "reused.jbundle"));
    }
    {
        BundlePackOptions options = encryptedOptions();
        options.sign = [](const Sha256::Digest&, PackSignature&, std::string& why) {
            why = "no signing key";
            return false;
        };
        BundlePackWriter writer(options);
        BundlePackStats stats;
        EXPECT_FALSE(writer.write(dir.path() / "unsigned.jbundle", stats, error));
        EXPECT_NE(error.find("no signing key"), std::string::npos) << error;
        EXPECT_FALSE(std::filesystem::exists(dir.path() / "unsigned.jbundle"));
    }
    {
        BundlePackOptions options;
        options.envelope.keyId.fill(1);
        BundlePackWriter writer(options);
        BundlePackStats stats;
        EXPECT_FALSE(writer.write(dir.path() / "keyed.jbundle", stats, error));
    }
}

}  // namespace BundlePackWriterTest_cpp
