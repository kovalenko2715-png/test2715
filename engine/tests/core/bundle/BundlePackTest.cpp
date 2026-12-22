// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include <gtest/gtest.h>

#include "bundle/BundlePack.h"
#include "io/JPak.h"
#include "io/watch/FileWatcher.h"
#include "util/Sha256.h"
#include "TempDir.h"

#include "zstd.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace BundlePackTest_cpp {

using namespace jasperengine;
using namespace jasperengine::bundle;

namespace {

    // a seekable XOR stream standing in for the real cipher: its key stream byte at position p
    // depends on the key, the nonce and p only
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

    void put16(std::vector<uint8_t>& out, uint16_t v) {
        out.push_back(static_cast<uint8_t>(v));
        out.push_back(static_cast<uint8_t>(v >> 8));
    }
    void put32(std::vector<uint8_t>& out, uint32_t v) {
        for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
    }
    void put64(std::vector<uint8_t>& out, uint64_t v) {
        for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (i * 8)));
    }
    void putText(std::vector<uint8_t>& out, const std::string& text) {
        put16(out, static_cast<uint16_t>(text.size()));
        out.insert(out.end(), text.begin(), text.end());
    }
    uint64_t align16(uint64_t v) {
        return (v + 15) / 16 * 16;
    }

    struct TestFile {
        std::string path;
        std::string data;
        bool compress = false;
        // hostile index values, written as they are
        uint64_t storedOverride = UINT64_MAX;
        uint64_t unpackedOverride = UINT64_MAX;
        uint64_t offsetOverride = UINT64_MAX;
    };

    struct TestPackSpec {
        std::vector<TestFile> files;
        std::shared_ptr<const XorCipher> cipher;
        bool sign = false;
        bool compressIndex = false;
        uint32_t version = BundlePack::VERSION;
        uint32_t extraFlags = 0;
        uint32_t trailerVersion = BundlePack::TRAILER_VERSION;
        uint32_t countOverride = UINT32_MAX;
        PackEnvelope envelope;
    };

    struct TestPack {
        std::vector<uint8_t> bytes;
        std::vector<uint64_t> offsets;
        // false on the alignment padding, the only bytes nothing vouches for
        std::vector<bool> covered;
        Sha256::Digest digest{};
    };

    PackNonce nonceOf(size_t i) {
        PackNonce nonce{};
        for (size_t k = 0; k < nonce.size(); k++) nonce[k] = static_cast<uint8_t>(i * 31 + k * 7 + 1);
        return nonce;
    }

    // a pack written by the layout in BundlePack.h, independent of the editor's writer; files in
    // the order given
    TestPack makePack(const TestPackSpec& spec) {
        TestPack pack;
        std::vector<uint8_t> envelope;
        put64(envelope, spec.envelope.buildStamp);
        envelope.insert(envelope.end(), spec.envelope.keyId.begin(), spec.envelope.keyId.end());
        putText(envelope, spec.envelope.name);
        putText(envelope, spec.envelope.platform);
        putText(envelope, spec.envelope.shaderLanguage);

        std::vector<std::vector<uint8_t>> blobs;
        std::vector<uint8_t> plainIndex;
        put32(plainIndex, spec.countOverride != UINT32_MAX ? spec.countOverride : static_cast<uint32_t>(spec.files.size()));
        uint64_t at = BundlePack::HEADER_BYTES + envelope.size();
        for (size_t i = 0; i < spec.files.size(); i++) {
            const TestFile& file = spec.files[i];
            std::vector<uint8_t> stored(file.data.begin(), file.data.end());
            if (file.compress) {
                std::vector<uint8_t> compressed(ZSTD_compressBound(stored.size()));
                const size_t written = ZSTD_compress(compressed.data(), compressed.size(), stored.data(), stored.size(), 3);
                compressed.resize(written);
                stored = std::move(compressed);
            }
            const PackNonce nonce = spec.cipher ? nonceOf(i) : PackNonce{};
            if (spec.cipher) spec.cipher->apply(nonce, 0, stored);
            Sha256 hasher;
            hasher.update(stored.data(), stored.size());
            const Sha256::Digest sha = hasher.finish();
            at = align16(at);
            pack.offsets.push_back(at);
            putText(plainIndex, file.path);
            put64(plainIndex, file.offsetOverride != UINT64_MAX ? file.offsetOverride : at);
            put64(plainIndex, file.storedOverride != UINT64_MAX ? file.storedOverride : stored.size());
            put64(plainIndex, file.unpackedOverride != UINT64_MAX ? file.unpackedOverride : file.data.size());
            plainIndex.push_back(file.compress ? 1 : 0);
            plainIndex.insert(plainIndex.end(), nonce.begin(), nonce.end());
            plainIndex.insert(plainIndex.end(), sha.begin(), sha.end());
            at += stored.size();
            blobs.push_back(std::move(stored));
        }
        const uint64_t indexOffset = align16(at);
        std::vector<uint8_t> storedIndex(BundlePack::INDEX_CHECK, BundlePack::INDEX_CHECK + 8);
        if (spec.compressIndex) {
            std::vector<uint8_t> compressed(ZSTD_compressBound(plainIndex.size()));
            compressed.resize(ZSTD_compress(compressed.data(), compressed.size(), plainIndex.data(), plainIndex.size(), 3));
            storedIndex.insert(storedIndex.end(), compressed.begin(), compressed.end());
        } else {
            storedIndex.insert(storedIndex.end(), plainIndex.begin(), plainIndex.end());
        }
        PackNonce indexNonce{};
        if (spec.cipher) {
            indexNonce.fill(0x77);
            spec.cipher->apply(indexNonce, 0, storedIndex);
        }

        std::vector<uint8_t>& out = pack.bytes;
        out.assign(BundlePack::MAGIC, BundlePack::MAGIC + 8);
        put32(out, spec.version);
        put32(out, (spec.cipher ? BundlePack::FLAG_ENCRYPTED : 0u) | (spec.sign ? BundlePack::FLAG_SIGNED : 0u) | spec.extraFlags);
        put32(out, static_cast<uint32_t>(envelope.size()));
        put32(out, spec.compressIndex ? 1u : 0u);
        put64(out, indexOffset);
        put64(out, storedIndex.size());
        put64(out, plainIndex.size());
        out.insert(out.end(), indexNonce.begin(), indexNonce.end());
        out.insert(out.end(), envelope.begin(), envelope.end());
        pack.covered.assign(out.size(), true);
        Sha256 digest;
        digest.update(out.data(), out.size());
        digest.update(storedIndex.data(), storedIndex.size());
        pack.digest = digest.finish();
        for (size_t i = 0; i < blobs.size(); i++) {
            out.resize(pack.offsets[i], 0);
            pack.covered.resize(pack.offsets[i], false);
            out.insert(out.end(), blobs[i].begin(), blobs[i].end());
            pack.covered.resize(out.size(), true);
        }
        out.resize(indexOffset, 0);
        pack.covered.resize(indexOffset, false);
        out.insert(out.end(), storedIndex.begin(), storedIndex.end());
        if (spec.sign) {
            out.insert(out.end(), BundlePack::TRAILER_MAGIC, BundlePack::TRAILER_MAGIC + 4);
            put32(out, spec.trailerVersion);
            for (uint8_t i = 1; i <= 8; i++) out.push_back(i);
            out.insert(out.end(), pack.digest.begin(), pack.digest.end());
            out.insert(out.end(), pack.digest.begin(), pack.digest.end());
        }
        pack.covered.resize(out.size(), true);
        return pack;
    }

    // the stand-in for Ed25519: the test signer signs a digest as itself, twice
    bool signatureMatches(const BundlePack& pack) {
        const PackSignature* signature = pack.signature();
        if (!signature) return false;
        const Sha256::Digest& digest = pack.signedDigest();
        return std::equal(digest.begin(), digest.end(), signature->signature.begin()) &&
               std::equal(digest.begin(), digest.end(), signature->signature.begin() + 32) &&
               signature->keyId == PackSignerId{1, 2, 3, 4, 5, 6, 7, 8};
    }

    std::string asString(const std::vector<uint8_t>& bytes) {
        return std::string(bytes.begin(), bytes.end());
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

    std::vector<TestFile> sampleFiles() {
        return {
            {"assets/images/logo.png", patterned(3000, 7)},
            {"bundle.json", std::string(2000, '{'), true},
            {"empty.txt", ""},
            {"lua/main.lua", "print('hello from a bundle') -- " + std::string(500, 'x'), true},
            {"scenes/3.jscn", patterned(700, 11)},
        };
    }

    PackEnvelope sampleEnvelope(bool keyed) {
        PackEnvelope envelope;
        envelope.name = "level2";
        envelope.buildStamp = 1765400000;
        envelope.platform = "linux";
        envelope.shaderLanguage = "glsl410";
        if (keyed) envelope.keyId.fill(0x5A);
        return envelope;
    }

    void expectAllRead(const BundlePack& pack, const std::vector<TestFile>& files) {
        ASSERT_EQ(pack.entries().size(), files.size());
        for (const TestFile& file : files) {
            std::vector<uint8_t> out;
            std::string error;
            ASSERT_TRUE(pack.read(file.path, out, &error)) << file.path << ": " << error;
            EXPECT_EQ(asString(out), file.data) << file.path;
        }
    }

}

TEST(BundlePack, ReadsAClearPackFromMemoryAndFile) {
    TestPackSpec spec;
    spec.files = sampleFiles();
    spec.envelope = sampleEnvelope(false);
    const TestPack built = makePack(spec);

    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openMemory(built.bytes, &error), PackStatus::Ok) << error;
    EXPECT_FALSE(pack.isEncrypted());
    EXPECT_FALSE(pack.isSigned());
    EXPECT_FALSE(pack.isLocked());
    EXPECT_EQ(pack.signature(), nullptr);
    EXPECT_EQ(pack.signedDigest(), built.digest);
    EXPECT_EQ(pack.envelope().name, "level2");
    EXPECT_EQ(pack.envelope().buildStamp, 1765400000u);
    EXPECT_EQ(pack.envelope().platform, "linux");
    EXPECT_EQ(pack.envelope().shaderLanguage, "glsl410");
    expectAllRead(pack, spec.files);

    const PackEntry* lua = pack.find("lua/main.lua");
    ASSERT_NE(lua, nullptr);
    EXPECT_EQ(lua->method, PackMethod::Zstd);
    EXPECT_LT(lua->storedSize, lua->unpackedSize);
    std::span<const uint8_t> view;
    EXPECT_FALSE(pack.view(*lua, view, &error));
    const PackEntry* logo = pack.find("assets/images/logo.png");
    ASSERT_NE(logo, nullptr);
    ASSERT_TRUE(pack.view(*logo, view, &error)) << error;
    EXPECT_EQ(std::string(view.begin(), view.end()), spec.files[0].data);
    EXPECT_EQ(view.data(), built.bytes.data() + logo->offset);
    EXPECT_EQ(logo->offset % BundlePack::ALIGNMENT, 0u);
    EXPECT_EQ(pack.unlock(nullptr, &error), PackStatus::Ok);

    test::TempDir dir;
    const auto path = dir.write("level2-linux.jbundle", asString(built.bytes));
    BundlePack filePack;
    ASSERT_EQ(filePack.openFile(path, &error), PackStatus::Ok) << error;
    expectAllRead(filePack, spec.files);
    EXPECT_FALSE(filePack.view(*filePack.find("assets/images/logo.png"), view, &error));
    std::vector<uint8_t> out;
    EXPECT_FALSE(filePack.read("assets/missing.png", out, &error));
    EXPECT_NE(error.find("assets/missing.png"), std::string::npos) << error;
}

// R32: data://bundles/ under a user folder whose name is not ASCII (Windows: the platform's open
// takes UTF-8, which the ANSI code page of path.string() is not)
TEST(BundlePack, OpensAFileUnderANonAsciiFolder) {
    TestPackSpec spec;
    spec.files = sampleFiles();
    spec.envelope = sampleEnvelope(false);
    const TestPack built = makePack(spec);
    test::TempDir dir;
    const std::filesystem::path folder = dir.path() / watch::pathFromUtf8("Jos\xC3\xA9 \xE4\xB8\xAD\xD0\x96");
    std::filesystem::create_directories(folder);
    const std::filesystem::path path = folder / "level2-linux.jbundle";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(built.bytes.data()), static_cast<std::streamsize>(built.bytes.size()));
    }

    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    expectAllRead(pack, spec.files);
    BundlePack missing;
    EXPECT_EQ(missing.openFile(folder / "none.jbundle", &error), PackStatus::IoError);
    EXPECT_NE(error.find("Jos\xC3\xA9 \xE4\xB8\xAD\xD0\x96"), std::string::npos) << "the message names the path in UTF-8: " << error;
}

// R31 on Windows too: a file a pack holds open can be deleted (Bundles.remove, a superseded build),
// and the pack still reads it until it closes it
TEST(BundlePack, AnOpenFileCanBeDeleted) {
    TestPackSpec spec;
    spec.files = sampleFiles();
    spec.envelope = sampleEnvelope(false);
    const TestPack built = makePack(spec);
    test::TempDir dir;
    const auto path = dir.write("level2-linux.jbundle", asString(built.bytes));
    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;

    std::error_code ec;
    EXPECT_TRUE(std::filesystem::remove(path, ec)) << ec.message();
    expectAllRead(pack, spec.files);
    pack.close();
    EXPECT_FALSE(std::filesystem::exists(path, ec));
}

TEST(BundlePack, OpensAnEncryptedPackOnlyWithItsKey) {
    TestPackSpec spec;
    spec.files = sampleFiles();
    spec.cipher = std::make_shared<XorCipher>(0x3C);
    spec.envelope = sampleEnvelope(true);
    spec.compressIndex = true;
    spec.sign = true;
    const TestPack built = makePack(spec);

    // neither the paths nor the files are in the clear
    const std::string raw = asString(built.bytes);
    EXPECT_EQ(raw.find("lua/main.lua"), std::string::npos);
    EXPECT_EQ(raw.find(spec.files[0].data.substr(0, 64)), std::string::npos);

    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openMemory(built.bytes, &error), PackStatus::Ok) << error;
    EXPECT_TRUE(pack.isEncrypted());
    EXPECT_TRUE(pack.isLocked());
    EXPECT_TRUE(pack.entries().empty());
    EXPECT_EQ(pack.envelope().name, "level2");
    EXPECT_EQ(pack.envelope().keyId, spec.envelope.keyId);
    // verified before any key
    EXPECT_TRUE(signatureMatches(pack));

    EXPECT_EQ(pack.unlock(std::make_shared<XorCipher>(0x3D), &error), PackStatus::WrongKey);
    EXPECT_NE(error.find("bad_key"), std::string::npos) << error;
    EXPECT_TRUE(pack.isLocked());
    EXPECT_TRUE(pack.entries().empty());
    EXPECT_EQ(pack.unlock(nullptr, &error), PackStatus::WrongKey);

    ASSERT_EQ(pack.unlock(spec.cipher, &error), PackStatus::Ok) << error;
    EXPECT_FALSE(pack.isLocked());
    expectAllRead(pack, spec.files);
    std::span<const uint8_t> view;
    EXPECT_FALSE(pack.view(*pack.find("scenes/3.jscn"), view, &error));
}

TEST(BundlePack, ReadsRangesAtAnyOffset) {
    for (const bool encrypted : {false, true}) {
        TestPackSpec spec;
        spec.files = sampleFiles();
        spec.files.push_back({"video/intro.av1", patterned(70000, 3)});
        spec.envelope = sampleEnvelope(encrypted);
        if (encrypted) spec.cipher = std::make_shared<XorCipher>(0x91);
        const TestPack built = makePack(spec);
        test::TempDir dir;
        const auto path = dir.write("ranges.jbundle", asString(built.bytes));
        for (const bool fromFile : {false, true}) {
            BundlePack pack;
            std::string error;
            ASSERT_EQ(fromFile ? pack.openFile(path, &error) : pack.openMemory(built.bytes, &error), PackStatus::Ok) << error;
            ASSERT_EQ(pack.unlock(spec.cipher, &error), PackStatus::Ok) << error;
            const PackEntry* video = pack.find("video/intro.av1");
            ASSERT_NE(video, nullptr);
            const std::string& data = spec.files.back().data;
            for (const auto& [from, count] : std::vector<std::pair<uint64_t, uint64_t>>{
                     {0, 1}, {1, 23}, {24, 25}, {4095, 4097}, {33333, 1}, {69999, 1}, {70000, 0}, {0, 70000}, {511, 20000}}) {
                std::vector<uint8_t> out(static_cast<size_t>(count));
                ASSERT_TRUE(pack.readRange(*video, from, out.data(), count, &error)) << from << "+" << count << ": " << error;
                EXPECT_EQ(asString(out), data.substr(static_cast<size_t>(from), static_cast<size_t>(count))) << from << "+" << count;
            }
            uint8_t byte = 0;
            EXPECT_FALSE(pack.readRange(*video, 70000, &byte, 1, &error));
            EXPECT_FALSE(pack.readRange(*video, UINT64_MAX, &byte, 2, &error));
            EXPECT_FALSE(pack.readRange(*pack.find("lua/main.lua"), 0, &byte, 1, &error));
            EXPECT_NE(error.find("compressed"), std::string::npos) << error;
        }
    }
}

TEST(BundlePack, FirstRangeReadChecksTheWholeEntry) {
    TestPackSpec spec;
    spec.files = {{"video/intro.av1", patterned(600000, 5)}};
    TestPack built = makePack(spec);
    // a byte near the end, far from the range asked for
    built.bytes[built.offsets[0] + 599990] ^= 0x01;
    test::TempDir dir;
    const auto path = dir.write("ranges.jbundle", asString(built.bytes));
    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    uint8_t out[16];
    EXPECT_FALSE(pack.readRange(pack.entries()[0], 0, out, sizeof(out), &error));
    EXPECT_NE(error.find("video/intro.av1"), std::string::npos) << error;
    EXPECT_NE(error.find("SHA-256"), std::string::npos) << error;
}

TEST(BundlePack, DetectsEveryFlippedByteOfASignedPack) {
    for (const bool encrypted : {false, true}) {
        TestPackSpec spec;
        spec.files = {{"a.txt", "alpha alpha alpha alpha", true}, {"b.bin", patterned(40, 9)}, {"c.txt", "c"}};
        spec.sign = true;
        spec.envelope = sampleEnvelope(encrypted);
        if (encrypted) spec.cipher = std::make_shared<XorCipher>(0x42);
        const TestPack built = makePack(spec);
        size_t flips = 0;
        for (size_t at = 0; at < built.bytes.size(); at++) {
            if (!built.covered[at]) continue;
            flips++;
            std::vector<uint8_t> bytes = built.bytes;
            bytes[at] ^= 0x10;
            BundlePack pack;
            std::string error;
            bool detected = pack.openMemory(bytes, &error) != PackStatus::Ok || !signatureMatches(pack) ||
                            pack.unlock(spec.cipher, &error) != PackStatus::Ok;
            for (size_t i = 0; !detected && i < spec.files.size(); i++) {
                std::vector<uint8_t> out;
                detected = !pack.read(spec.files[i].path, out, &error);
            }
            EXPECT_TRUE(detected) << (encrypted ? "encrypted" : "clear") << " pack, byte " << at;
        }
        EXPECT_GT(flips, 300u);
    }
}

TEST(BundlePack, FlippedBlobByteFailsItsReadNamingTheEntry) {
    TestPackSpec spec;
    spec.files = {{"a.txt", "aaaa"}, {"lua/b.lua", std::string(300, 'b'), true}};
    TestPack built = makePack(spec);
    built.bytes[built.offsets[1] + 3] ^= 0xFF;
    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openMemory(built.bytes, &error), PackStatus::Ok) << error;
    std::vector<uint8_t> out;
    EXPECT_TRUE(pack.read("a.txt", out, &error)) << error;
    EXPECT_FALSE(pack.read("lua/b.lua", out, &error));
    EXPECT_TRUE(out.empty());
    EXPECT_NE(error.find("lua/b.lua"), std::string::npos) << error;
    EXPECT_NE(error.find("SHA-256"), std::string::npos) << error;
}

TEST(BundlePack, RefusesEveryTruncation) {
    for (const bool sign : {false, true}) {
        TestPackSpec spec;
        spec.files = sampleFiles();
        spec.sign = sign;
        const TestPack built = makePack(spec);
        for (size_t size = 1; size < built.bytes.size(); size++) {
            BundlePack pack;
            std::string error;
            EXPECT_NE(pack.openMemory(std::span<const uint8_t>(built.bytes.data(), size), &error), PackStatus::Ok) << size;
            EXPECT_FALSE(pack.isOpen());
        }
        test::TempDir dir;
        const auto path = dir.write("cut.jbundle", asString(built.bytes).substr(0, built.bytes.size() - 1));
        BundlePack pack;
        std::string error;
        EXPECT_EQ(pack.openFile(path, &error), PackStatus::Corrupt);
        // and one byte too many
        std::vector<uint8_t> longer = built.bytes;
        longer.push_back(0);
        EXPECT_EQ(pack.openMemory(longer, &error), PackStatus::Corrupt);
    }
}

TEST(BundlePack, RefusesHostileSizes) {
    auto refused = [](TestPackSpec spec, const char* what) {
        const TestPack built = makePack(spec);
        BundlePack pack;
        std::string error;
        const PackStatus status = pack.openMemory(built.bytes, &error);
        EXPECT_EQ(status, PackStatus::Corrupt) << what << ": " << error;
    };
    const TestFile base = {"a.bin", "0123456789abcdef0123456789abcdef", true};
    TestPackSpec spec;
    spec.files = {base};
    spec.files[0].unpackedOverride = BundlePack::MAX_ZSTD_UNPACKED_BYTES + 1;
    refused(spec, "a compressed entry past the unpacked limit");
    spec.files = {base};
    spec.files[0].storedOverride = UINT64_MAX - 8;
    refused(spec, "a stored size past the file");
    spec.files = {base};
    spec.files[0].offsetOverride = UINT64_MAX - 15;
    refused(spec, "an offset past the file");
    spec.files = {base};
    spec.files[0].offsetOverride = 32;
    refused(spec, "an offset inside the header");
    spec.files = {base, {"b.bin", "bbbb"}};
    spec.files[1].offsetOverride = 0;
    refused(spec, "an offset before the previous blob");
    spec.files = {{"a.bin", "stored"}};
    spec.files[0].unpackedOverride = 7;
    refused(spec, "a stored entry whose sizes differ");
    spec.files = {base};
    spec.countOverride = 0xFFFFFFFFu - 1;
    refused(spec, "a count the index cannot hold");

    // header fields: the index stored size, its offset and the envelope size
    spec = {};
    spec.files = {base};
    const TestPack good = makePack(spec);
    for (const auto& [field, value] : std::vector<std::pair<size_t, uint64_t>>{
             {32, UINT64_MAX}, {32, 1ull << 40}, {24, UINT64_MAX - 15}, {24, 16}, {40, UINT64_MAX}, {40, 0}}) {
        std::vector<uint8_t> bytes = good.bytes;
        for (int i = 0; i < 8; i++) bytes[field + i] = static_cast<uint8_t>(value >> (i * 8));
        BundlePack pack;
        std::string error;
        EXPECT_EQ(pack.openMemory(bytes, &error), PackStatus::Corrupt) << "header field " << field << " = " << value;
    }
    std::vector<uint8_t> bytes = good.bytes;
    bytes[16] = bytes[17] = bytes[18] = bytes[19] = 0xFF;
    BundlePack pack;
    std::string error;
    EXPECT_EQ(pack.openMemory(bytes, &error), PackStatus::Corrupt);

    // a compressed entry that lies about its unpacked size fails its read, in both directions
    for (const uint64_t unpacked : {base.data.size() + 1, base.data.size() - 1}) {
        spec = {};
        spec.files = {base};
        spec.files[0].unpackedOverride = unpacked;
        const TestPack lying = makePack(spec);
        ASSERT_EQ(pack.openMemory(lying.bytes, &error), PackStatus::Ok) << error;
        std::vector<uint8_t> out;
        EXPECT_FALSE(pack.read("a.bin", out, &error));
        EXPECT_NE(error.find("a.bin"), std::string::npos) << error;
    }
}

TEST(BundlePack, RefusesIllegalPathsCaseCollisionsAndDisorder) {
    for (const char* path : {"/abs.txt", "C:/x.txt", "a/../b.txt", "a/./b.txt", "a//b.txt", "a\\b.txt", "a/", ""}) {
        TestPackSpec spec;
        spec.files = {{path, "x"}};
        const TestPack built = makePack(spec);
        BundlePack pack;
        std::string error;
        EXPECT_EQ(pack.openMemory(built.bytes, &error), PackStatus::Corrupt) << path;
        EXPECT_NE(error.find("illegal"), std::string::npos) << error;
    }
    TestPackSpec spec;
    spec.files = {{"Foo.png", "1"}, {"foo.png", "2"}};
    BundlePack pack;
    std::string error;
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::Corrupt);
    EXPECT_NE(error.find("case"), std::string::npos) << error;
    spec.files = {{"b.txt", "1"}, {"a.txt", "2"}};
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::Corrupt);
    EXPECT_NE(error.find("order"), std::string::npos) << error;
    spec.files = {{"a.txt", "1"}, {"a.txt", "2"}};
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::Corrupt);
}

TEST(BundlePack, VersionsAreRefusedWithClearMessages) {
    TestPackSpec spec;
    spec.files = {{"a.txt", "a"}};
    const TestPack v2 = makePack(spec);

    // a version 1 reader refuses version 2 by the check it already has
    JPak v1Reader;
    std::string error;
    EXPECT_FALSE(v1Reader.openMemory(v2.bytes, &error));
    EXPECT_NE(error.find("version 2"), std::string::npos) << error;

    // and this reader refuses version 1, which it is not
    std::vector<uint8_t> v1(JPak::MAGIC, JPak::MAGIC + 8);
    put32(v1, 1);
    put32(v1, 0);
    put64(v1, 0);
    BundlePack pack;
    EXPECT_EQ(pack.openMemory(v1, &error), PackStatus::NotAPack);
    EXPECT_NE(error.find("version 1"), std::string::npos) << error;

    spec.version = 3;
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::NeedsAppUpdate);
    EXPECT_NE(error.find("needs_app_update"), std::string::npos) << error;
    spec.version = BundlePack::VERSION;
    spec.extraFlags = 4;
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::NeedsAppUpdate);
    spec.extraFlags = 0;
    spec.sign = true;
    spec.trailerVersion = 2;
    EXPECT_EQ(pack.openMemory(makePack(spec).bytes, &error), PackStatus::NeedsAppUpdate);
    EXPECT_NE(error.find("needs_app_update"), std::string::npos) << error;

    std::vector<uint8_t> bad = v2.bytes;
    bad[0] = 'X';
    EXPECT_EQ(pack.openMemory(bad, &error), PackStatus::NotAPack);
    EXPECT_NE(error.find("magic"), std::string::npos) << error;
    EXPECT_EQ(pack.openMemory(std::span<const uint8_t>(), &error), PackStatus::NotAPack);
}

TEST(BundlePack, ServesConcurrentReads) {
    TestPackSpec spec;
    spec.files = sampleFiles();
    spec.files.push_back({"video/intro.av1", patterned(300000, 13)});
    spec.cipher = std::make_shared<XorCipher>(0x11);
    spec.envelope = sampleEnvelope(true);
    const TestPack built = makePack(spec);
    test::TempDir dir;
    const auto path = dir.write("threads.jbundle", asString(built.bytes));
    BundlePack pack;
    std::string error;
    ASSERT_EQ(pack.openFile(path, &error), PackStatus::Ok) << error;
    ASSERT_EQ(pack.unlock(spec.cipher, &error), PackStatus::Ok) << error;
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; t++) {
        threads.emplace_back([&, t] {
            for (int round = 0; round < 20; round++) {
                for (const TestFile& file : spec.files) {
                    std::vector<uint8_t> out;
                    if (!pack.read(file.path, out, nullptr) || asString(out) != file.data) failures++;
                }
                const PackEntry& video = *pack.find("video/intro.av1");
                const uint64_t from = static_cast<uint64_t>(t * 70001 + round * 997) % 290000;
                std::vector<uint8_t> out(1000);
                if (!pack.readRange(video, from, out.data(), out.size(), nullptr) ||
                    asString(out) != spec.files.back().data.substr(static_cast<size_t>(from), 1000)) {
                    failures++;
                }
            }
        });
    }
    for (std::thread& thread : threads) thread.join();
    EXPECT_EQ(failures.load(), 0);
}

}  // namespace BundlePackTest_cpp
