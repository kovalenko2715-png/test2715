// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The cook end to end on the generated corpus (spec S14): the cache key (AC1), the raw path and
// the cook agreeing on uncompressed levels (AC2), quality floors (AC4), sizes (AC5, R17, R18),
// byte-identical output at any concurrency (AC6), the BC7 foliage repair, cubes and their CPU
// copy, metadata (R32) and cancellation.

#include <gtest/gtest.h>
#include "texture/TextureData.h"

#include "support/EditorTestSupport.h"
#include "support/TextureCorpus.h"

#include "Engine.h"
#include "Project.h"
#include "io/AssetIOService.h"
#include "jobs/JobSystem.h"
#include "pool/TextureDataPool.h"
#include "support/SystemTestAccess.h"
#include "texture/Ktx2.h"
#include "texture/TextureCookQueue.h"
#include "texture/TextureCooker.h"
#include "texture/TextureDecode.h"
#include "texture/TextureEncoders.h"
#include "texture/TexturePrepare.h"
#include "util/PngWriter.h"

#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <vector>

namespace jasperengine::editor {
    struct TextureCookQueueTestAccess {
        static void expireRereads(TextureCookQueue& queue){
            std::lock_guard<std::mutex> lock(queue.mutex);
            for (auto& pending : queue.rereads) pending.second = (std::chrono::steady_clock::time_point::min)();
        }
    };
}

namespace TextureCookTest_cpp {

using namespace jasperengine;
using namespace jasperengine::editor;
using namespace jasperengine::editor::test;
namespace fs = std::filesystem;

namespace {

    // the corpus edge the unit tests cook at (the benchmark cooks the spec's full sizes)
    constexpr int kCookTestSize = 512;

    struct CookBench {
        ScratchDir scratch;
        TextureCookCache cache;
        explicit CookBench(const std::string& name): scratch(name){
            cache.open(scratch.path / "cache", "", 1ull << 32);
        }
        ~CookBench(){ cache.close(); }

        fs::path source(const std::string& name, int size = kCookTestSize){
            const fs::path file = scratch.path / "src" / (name + (name == "sky" ? ".hdr" : ".png"));
            std::error_code ec;
            if (!fs::exists(file, ec))
                writeCorpusImage(corpusImage(name, size, size), scratch.path / "src");
            return file;
        }

        TextureCookResult cook(const fs::path& file, const TextureImportSettings& settings, TextureFamily textureCookFamily,
                               const std::function<bool()>& cancelled = nullptr){
            TextureCookRequest request;
            request.source = file;
            request.assetPath = file.filename().generic_string();
            request.settings = settings;
            request.family = textureCookFamily;
            return TextureCooker::cook(cache, request, cancelled);
        }

        std::vector<uint8_t> artifact(const std::string& key){
            std::vector<uint8_t> bytes;
            cache.readArtifact(key, bytes);
            return bytes;
        }
    };

    TextureImportSettings cookSettings(TextureImportType type, TextureCookQuality quality, const std::string& format = std::string(),
                                       TextureFamily textureCookFamily = TextureFamily::Desktop, float rdo = -1.0f){
        TextureImportSettings settings;
        settings.type = type;
        settings.quality = quality;
        if (!format.empty() || rdo >= 0.0f){
            TexturePlatformSettings& p = settings.platforms[(size_t)textureCookFamily];
            p.override = true;
            if (!format.empty()) p.format = format;
            if (rdo >= 0.0f) p.rdo = rdo;
        }
        return settings;
    }

    double cookPsnr(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, size_t texels){
        double squared = 0.0;
        for (size_t i = 0; i < texels; i++)
            for (int c = 0; c < 3; c++){
                const double d = (double)a[i * 4 + c] - b[i * 4 + c];
                squared += d * d;
            }
        const double mse = squared / (double)(texels * 3);
        return mse <= 1e-12 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
    }

    // the prepared mip 0 a cook compares against (RGBA8 layouts)
    PreparedTexture cookReference(const fs::path& file, const TextureImportSettings& settings, TextureFamily textureCookFamily){
        std::array<TextureData, 6> faces;
        std::string error;
        EXPECT_GT(TextureCooker::decodeSource(file, false, faces, error), 0) << error;
        PreparedTexture prepared;
        const TextureProcessing processing = settings.resolve(textureCookFamily, TextureProjectSettings()).processing();
        EXPECT_TRUE(TexturePrepare::prepare({&faces[0]}, processing, prepared, error)) << error;
        return prepared;
    }

    // the floors of AC4 (dB), calibrated to the measured value - 1 dB, never above the spec's
    struct Floor {
        const char* what;
        TextureFamily family;
        std::string format;     // the explicit format (empty: the table's at `quality`)
        TextureCookQuality quality;
        float rdo;
        double floor;
    };

    std::string pngChunk(const char* type, const std::string& data){
        std::string chunk;
        for (int shift = 24; shift >= 0; shift -= 8)
            chunk += (char)((data.size() >> shift) & 0xff);
        chunk += std::string(type, 4) + data;
        uint32_t crc = 0xffffffffu;
        for (size_t i = 4; i < chunk.size(); i++){
            crc ^= (uint8_t)chunk[i];
            for (int bit = 0; bit < 8; bit++)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
        crc ^= 0xffffffffu;
        for (int shift = 24; shift >= 0; shift -= 8)
            chunk += (char)((crc >> shift) & 0xff);
        return chunk;
    }

    // An RGBA8 PNG with stored (uncompressed) deflate blocks and an iTXt chunk holding `recipe`,
    // as a title-art bake carries its recipe: another file than writePng's for the same pixels
    bool writeTestPng(const fs::path& path, const CorpusImage& image, const std::string& recipe){
        std::string raw;
        for (int y = 0; y < image.height; y++){
            raw += '\0';
            raw.append(reinterpret_cast<const char*>(image.rgba.data()) + (size_t)y * image.width * 4, (size_t)image.width * 4);
        }
        std::string zlib = "\x78\x01";
        for (size_t at = 0; at < raw.size() || at == 0; at += 65535){
            const size_t length = std::min<size_t>(65535, raw.size() - at);
            zlib += (char)(at + length >= raw.size() ? 1 : 0);
            zlib += (char)(length & 0xff);
            zlib += (char)(length >> 8);
            zlib += (char)(~length & 0xff);
            zlib += (char)((~length >> 8) & 0xff);
            zlib += raw.substr(at, length);
        }
        uint32_t s1 = 1, s2 = 0;
        for (char ch : raw){
            s1 = (s1 + (uint8_t)ch) % 65521;
            s2 = (s2 + s1) % 65521;
        }
        const uint32_t adler = (s2 << 16) | s1;
        for (int shift = 24; shift >= 0; shift -= 8)
            zlib += (char)((adler >> shift) & 0xff);
        std::string header;
        for (uint32_t value : {(uint32_t)image.width, (uint32_t)image.height})
            for (int shift = 24; shift >= 0; shift -= 8)
                header += (char)((value >> shift) & 0xff);
        header += std::string("\x08\x06\x00\x00\x00", 5);
        const std::string png = std::string("\x89PNG\r\n\x1a\n", 8) + pngChunk("IHDR", header) +
                                pngChunk("iTXt", std::string("jasperengine.recipe\0\0\0\0\0", 24) + recipe) + pngChunk("IDAT", zlib) +
                                pngChunk("IEND", std::string());
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(png.data(), (std::streamsize)png.size());
        return (bool)out;
    }

    bool readTestFile(const fs::path& path, std::string& out){
        std::ifstream in(path, std::ios::binary);
        if (!in)
            return false;
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    }

    const std::vector<std::string>& colourCorpus(){
        static const std::vector<std::string> names = {"photo", "albedo", "gradient"};
        return names;
    }

}

// ---- AC1

TEST(TextureCookKey, StableForTheSameInputs){
    ResolvedTextureSettings settings;
    TextureFormatChoice choice;
    choice.format = GpuTextureFormat::BC7;
    choice.rdoLambda = 1.0f;
    choice.zstdLevel = 15;
    const std::string sha(64, 'a');
    const std::string key = TextureCookCache::key(sha, settings, TextureFamily::Desktop, choice);
    EXPECT_EQ(key.size(), 64u);
    EXPECT_EQ(key, TextureCookCache::key(sha, settings, TextureFamily::Desktop, choice));
    // the numbers of a key print without the locale: a decimal comma never reaches it
    std::locale previous = std::locale::global(std::locale::classic());
    EXPECT_EQ(textureCanonicalNumber(0.5f), "0.5");
    EXPECT_EQ(textureCanonicalNumber(-1.0f), "-1");
    EXPECT_EQ(textureCanonicalNumber(128.0f), "128");
    EXPECT_EQ(textureCanonicalNumber(0.123456f), "0.123456");
    std::locale::global(previous);
}

TEST(TextureCookKey, EveryInputChangesIt){
    ResolvedTextureSettings settings;
    TextureFormatChoice choice;
    choice.format = GpuTextureFormat::BC1;
    choice.zstdLevel = 15;
    const std::string sha(64, 'a');
    const std::string reference = TextureCookCache::key(sha, settings, TextureFamily::Desktop, choice);
    std::set<std::string> keys = {reference};
    auto differs = [&](const std::string& key, const char* what){
        EXPECT_TRUE(keys.insert(key).second) << what;
    };
    differs(TextureCookCache::key(std::string(63, 'a') + "b", settings, TextureFamily::Desktop, choice), "pixels");
    // under a step the file's own hash joins (the step's outcome reads it, S46 R33)
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, choice, "step", sha), "step");
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, choice, "step", std::string(64, 'c')), "the file under a step");
    differs(TextureCookCache::key(sha, settings, TextureFamily::Mobile, choice), "family");
    TextureFormatChoice other = choice;
    other.format = GpuTextureFormat::BC7;
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, other), "format");
    other = choice;
    other.zstdLevel = 19;
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, other), "zstd");
    other = choice;
    other.sizeMultiple = 4;
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, other), "multiple of 4");
    other = choice;
    other.codec = TextureCodec::UASTC;
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, other), "codec (and its encoder)");
    other = choice;
    other.format = GpuTextureFormat::BC7;
    other.rdoLambda = 0.5f;
    differs(TextureCookCache::key(sha, settings, TextureFamily::Desktop, other), "rdo");
    ResolvedTextureSettings changed = settings;
    changed.maxSize = 1024;
    differs(TextureCookCache::key(sha, changed, TextureFamily::Desktop, choice), "maxSize");
    changed = settings;
    changed.cpuReadable = true;
    differs(TextureCookCache::key(sha, changed, TextureFamily::Desktop, choice), "cpu readable");
    changed = settings;
    changed.strategy = TextureSizeStrategy::Fit;
    differs(TextureCookCache::key(sha, changed, TextureFamily::Desktop, choice), "project strategy");
    // every settings field is in the canonical text (TextureImportSettings.CanonicalFormChangesWithEveryField)
}

TEST(TextureCookKey, FollowsTheContentNotTheName){
    CookBench bench("cook-key");
    const fs::path a = bench.source("albedo", 64);
    const fs::path b = a.parent_path() / "renamed.png";
    fs::copy_file(a, b);
    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult first = bench.cook(a, settings, TextureFamily::Desktop);
    ASSERT_TRUE(first.ok) << first.error;
    EXPECT_FALSE(first.cacheHit);
    const TextureCookResult second = bench.cook(b, settings, TextureFamily::Desktop);
    ASSERT_TRUE(second.ok) << second.error;
    EXPECT_EQ(second.plan.key, first.plan.key);
    EXPECT_TRUE(second.cacheHit);

    // one decoded pixel of the source: another key (a byte the decoder does not read, such as
    // the zlib checksum, no longer is one: owner decision 2026-12-08)
    CorpusImage image = corpusImage("albedo", 64, 64);
    image.rgba[0] = (uint8_t)(image.rgba[0] ^ 0x01);
    const fs::path changedDir = bench.scratch.path / "changed";
    const fs::path changed = writeCorpusImage(image, changedDir);
    TextureCookPlan plan;
    std::string error;
    TextureCookRequest request;
    request.source = changed;
    request.settings = settings;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, plan, error)) << error;
    EXPECT_NE(plan.key, first.plan.key);
}

TEST(TextureCookKey, FollowsThePixelsNotTheFileBytes){
    // the title3d-fixed case: a re-bake writes the same pixels with another editor_version in its
    // recipe chunk, and another encoder may compress them otherwise
    CookBench bench("cook-key-pixels");
    const CorpusImage image = corpusImage("albedo", 64, 64);
    const fs::path dir = bench.scratch.path / "src";
    const fs::path a = dir / "a.png", b = dir / "b.png", c = dir / "c.png";
    ASSERT_TRUE(writeTestPng(a, image, "{\"editor_version\":\"nightly-20261207\"}"));
    ASSERT_TRUE(writeTestPng(b, image, "{\"editor_version\":\"nightly-20261208\"}"));
    ASSERT_TRUE(writePng(c, image.width, image.height, 4, image.rgba.data(), image.width * 4, io::Durability::Cache));
    std::string bytesA, bytesB, bytesC;
    ASSERT_TRUE(readTestFile(a, bytesA) && readTestFile(b, bytesB) && readTestFile(c, bytesC));
    ASSERT_NE(bytesA, bytesB);
    ASSERT_NE(bytesA, bytesC);

    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult first = bench.cook(a, settings, TextureFamily::Desktop);
    ASSERT_TRUE(first.ok) << first.error;
    EXPECT_FALSE(first.cacheHit);
    for (const fs::path& other : {b, c}){
        const TextureCookResult again = bench.cook(other, settings, TextureFamily::Desktop);
        ASSERT_TRUE(again.ok) << again.error;
        EXPECT_EQ(again.plan.key, first.plan.key) << other.filename();
        EXPECT_NE(again.plan.sourceSha256, first.plan.sourceSha256) << other.filename();
        EXPECT_TRUE(again.cacheHit) << other.filename();
        // the report's source size is the file's own
        EXPECT_EQ(again.record.sourceBytes, (uint64_t)fs::file_size(other)) << other.filename();
    }

    // the same pixels with another import setting: another key
    const TextureCookResult high = bench.cook(b, cookSettings(TextureImportType::Default, TextureCookQuality::High), TextureFamily::Desktop);
    ASSERT_TRUE(high.ok) << high.error;
    EXPECT_NE(high.plan.key, first.plan.key);
}

TEST(TextureCook, AnUnchangedSourceIsNotDecodedAgain){
    CookBench bench("cook-decodes");
    const CorpusImage image = corpusImage("albedo", 64, 64);
    const fs::path file = bench.scratch.path / "src" / "logo.png";
    ASSERT_TRUE(writeTestPng(file, image, "{\"editor_version\":\"nightly-20261207\"}"));
    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult first = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(first.ok) << first.error;

    uint64_t decodes = TextureCooker::sourceDecodes(), encodes = TextureCooker::encodes();
    const TextureCookResult unchanged = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(unchanged.ok) << unchanged.error;
    EXPECT_TRUE(unchanged.cacheHit);
    EXPECT_EQ(TextureCooker::sourceDecodes() - decodes, 0u);
    EXPECT_EQ(TextureCooker::encodes() - encodes, 0u);

    // a re-bake with the same pixels: decoded once to hash them, nothing encoded
    ASSERT_TRUE(writeTestPng(file, image, "{\"editor_version\":\"nightly-20261208\"}"));
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
    decodes = TextureCooker::sourceDecodes();
    encodes = TextureCooker::encodes();
    const TextureCookResult rebaked = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(rebaked.ok) << rebaked.error;
    EXPECT_TRUE(rebaked.cacheHit);
    EXPECT_EQ(rebaked.plan.key, first.plan.key);
    EXPECT_EQ(TextureCooker::sourceDecodes() - decodes, 1u);
    EXPECT_EQ(TextureCooker::encodes() - encodes, 0u);
}

TEST(TextureCookCache, AdoptsAnArtifactCookedUnderTheFileBytesKey){
    // a cache of an editor before cooks were named by their pixels: its artifacts are reused
    CookBench bench("cook-legacy");
    const fs::path file = bench.source("albedo", 64);
    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult first = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(first.ok) << first.error;
    const TextureCookPlan& plan = first.plan;
    const std::string legacy = TextureCookCache::legacyKey(plan.sourceSha256, plan.resolved, TextureFamily::Desktop, plan.choice);
    ASSERT_NE(legacy, plan.key);
    // move the artifact to the key the editor before named it by
    TextureCookRecord record = first.record;
    record.key = legacy;
    const std::vector<uint8_t> ktx2 = bench.artifact(plan.key);
    ASSERT_FALSE(ktx2.empty());
    std::string error;
    ASSERT_TRUE(bench.cache.store(legacy, ktx2, nullptr, record, error)) << error;
    for (const char* suffix : {".json", ".ktx2"})
        fs::remove(bench.cache.artifactPath(plan.key, suffix));
    ASSERT_FALSE(bench.cache.has(plan.key));

    const uint64_t encodes = TextureCooker::encodes();
    const TextureCookResult again = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(again.ok) << again.error;
    EXPECT_TRUE(again.cacheHit);
    EXPECT_EQ(again.plan.key, plan.key);
    EXPECT_EQ(again.record.key, plan.key);
    EXPECT_EQ(TextureCooker::encodes() - encodes, 0u);
    EXPECT_EQ(bench.artifact(plan.key), ktx2);
}

TEST(TextureCookCache, ASourcesEntryWithoutPixelsIsDecodedAgain){
    // a sources.json of an editor before cooks were named by their pixels
    CookBench bench("cook-old-sources");
    const fs::path file = bench.source("albedo", 64);
    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult first = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(first.ok) << first.error;
    bench.cache.close();
    const fs::path table = bench.scratch.path / "cache" / "sources.json";
    std::string text;
    ASSERT_TRUE(readTestFile(table, text));
    Json json = Json::parse(text);
    ASSERT_EQ(json["sources"].size(), 1u);
    for (Json& entry : json["sources"])
        entry["analysis"].erase("pixels");
    std::ofstream(table, std::ios::binary | std::ios::trunc) << json.dump(1);
    bench.cache.open(bench.scratch.path / "cache", "", 1ull << 32);

    const uint64_t decodes = TextureCooker::sourceDecodes();
    TextureCookPlan plan;
    std::string error;
    TextureCookRequest request;
    request.source = file;
    request.settings = settings;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, plan, error)) << error;
    EXPECT_EQ(TextureCooker::sourceDecodes() - decodes, 1u);
    EXPECT_EQ(plan.key, first.plan.key);
}

// ---- AC2 (the cook side): the raw path and an uncompressed cook give the same bytes

TEST(TextureCook, RawPathAndUncompressedCookAgree){
    CookBench bench("cook-raw");
    for (const std::string& name : {std::string("photo"), std::string("foliage"), std::string("normal"), std::string("mask")}){
        SCOPED_TRACE(name);
        const fs::path file = bench.source(name, 128);
        const CorpusImage image = corpusImage(name, 8, 8);
        TextureImportSettings settings = cookSettings(image.type, TextureCookQuality::None);
        if (name == "foliage") settings.preserveCoverage = true;
        const TextureCookResult result = bench.cook(file, settings, TextureFamily::Desktop);
        ASSERT_TRUE(result.ok) << result.error;
        const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
        Ktx2MemorySource source(bytes);
        Ktx2Image cooked;
        std::string error;
        ASSERT_TRUE(Ktx2::read(source, 0, cooked, error)) << error;

        // the raw path: TexturePrepare with the import processing, then the uncompressed levels
        const PreparedTexture prepared = cookReference(file, settings, TextureFamily::Desktop);
        std::vector<std::vector<uint8_t>> levels;
        ASSERT_TRUE(TexturePrepare::toUncompressed(prepared, TexturePrepare::uncompressedFormat(prepared.layout), levels, error)) << error;
        ASSERT_EQ(cooked.levels.size(), levels.size());
        for (size_t level = 0; level < levels.size(); level++)
            EXPECT_EQ(cooked.levels[level], levels[level]) << "level " << level;
    }
}

// An explicit uncompressed format the type's levels do not fit (RGBA8 on a normal map, whose levels
// are RG): the cook stores the type's own format and reports it, never fails every cook (#92)
TEST(TextureCook, AnUncompressedFormatTheTypeCannotHoldCooksTheTypesOwn){
    CookBench bench("cook-normal-rgba8");
    const fs::path file = bench.source("normal", 64);
    const TextureCookResult result = bench.cook(file, cookSettings(TextureImportType::Normal, TextureCookQuality::Normal, "RGBA8"), TextureFamily::Desktop);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.record.format, "RG8");
    ASSERT_FALSE(result.record.warnings.empty());
    EXPECT_NE(result.record.warnings[0].find("RGBA8 cannot hold"), std::string::npos) << result.record.warnings[0];
}

// A texture over the family's default Max Size is clamped, and the cook says so as it does for an
// explicit Max Size (#91: a 3072 px timing map was cooked down to 2048 without a word)
TEST(TextureCook, AClampByTheDefaultMaxSizeIsAWarning){
    CookBench bench("cook-default-clamp");
    TextureCookRequest request;
    request.source = bench.source("photo", 64);
    request.assetPath = "photo.png";
    request.project.defaultMaxSize[(size_t)TextureFamily::Desktop] = 32;
    TextureCookPlan plan;
    std::string error;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, plan, error)) << error;
    ASSERT_EQ(plan.choice.warnings.size(), 1u);
    EXPECT_NE(plan.choice.warnings[0].find("64x64 is clamped to 32x32 by Max Size 32 (the default"), std::string::npos) << plan.choice.warnings[0];
    request.settings.maxSize = 32;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, plan, error)) << error;
    ASSERT_EQ(plan.choice.warnings.size(), 1u);
    EXPECT_EQ(plan.choice.warnings[0].find("the default"), std::string::npos) << plan.choice.warnings[0];
}

// Preferences > Uncompressed Desktop Previews (#339): the editor's own desktop cook of a colour
// texture is RGBA8 under its own key, so a software renderer samples no BC7 / BC1, while the
// texture's settings (what a build cooks) still give BC
TEST(TextureCook, UncompressedPreviewsCookRgba8UnderTheirOwnKey){
    CookBench bench("cook-uncompressed-preview");
    TextureCookRequest request;
    request.source = bench.source("photo", 64);
    request.assetPath = "photo.png";
    request.settings = cookSettings(TextureImportType::Default, TextureCookQuality::High, "BC7");
    TextureCookPlan build, preview;
    std::string error;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, build, error)) << error;
    EXPECT_EQ(build.choice.format, GpuTextureFormat::BC7);
    request.uncompressedPreview = true;
    ASSERT_TRUE(TextureCooker::plan(bench.cache, request, preview, error)) << error;
    EXPECT_TRUE(preview.choice.uncompressed);
    EXPECT_EQ(preview.choice.format, GpuTextureFormat::RGBA8);
    EXPECT_NE(preview.key, build.key);
    const TextureCookResult cooked = TextureCooker::cook(bench.cache, request, nullptr);
    ASSERT_TRUE(cooked.ok) << cooked.error;
    EXPECT_EQ(cooked.record.format, "RGBA8");
}

// S42 AC3 (R4): a 256 x 128 sprite with pixelArt: true cooks to one RGBA8 level on every family
// (uncompressed, zstd: lossless), and each decodes to the source's bytes exactly
TEST(TextureCook, PixelArtLossless){
    CookBench bench("cook-pixel-art");
    CorpusImage image = corpusImage("photo", 256, 128);
    image.name = "pixel_sprite";
    for (size_t i = 3; i < image.rgba.size(); i += 4) image.rgba[i] = 255;   // opaque: Alpha Clip and bleeding keep every byte
    const fs::path file = writeCorpusImage(image, bench.scratch.path / "src");
    TextureImportSettings settings;
    settings.pixelArt = true;
    for (TextureFamily textureCookFamily : {TextureFamily::Desktop, TextureFamily::Mobile, TextureFamily::AndroidEtc2, TextureFamily::Web}){
        SCOPED_TRACE(textureFamilyName(textureCookFamily));
        const TextureCookResult result = bench.cook(file, settings, textureCookFamily);
        ASSERT_TRUE(result.ok) << result.error;
        const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
        Ktx2MemorySource source(bytes);
        Ktx2Image cooked;
        std::string error;
        ASSERT_TRUE(Ktx2::read(source, 0, cooked, error)) << error;
        EXPECT_EQ(cooked.info.format, GpuTextureFormat::RGBA8);
        ASSERT_EQ(cooked.levels.size(), 1u) << "no mipmaps";
        ASSERT_EQ(cooked.levels[0].size(), image.rgba.size());
        EXPECT_TRUE(cooked.levels[0] == image.rgba) << "the cooked level is the source, byte for byte";
    }
    // red control: the same texture without Pixel Art is block-compressed with a mip chain
    const TextureCookResult lossy = bench.cook(file, TextureImportSettings(), TextureFamily::Desktop);
    ASSERT_TRUE(lossy.ok) << lossy.error;
    const std::vector<uint8_t> lossyBytes = bench.artifact(lossy.record.key);
    Ktx2MemorySource lossySource(lossyBytes);
    Ktx2Image lossyImage;
    std::string error;
    ASSERT_TRUE(Ktx2::read(lossySource, 0, lossyImage, error)) << error;
    EXPECT_GT(lossyImage.levels.size(), 1u);
}

// ---- R32 metadata, cubes and the CPU copy, cancellation

TEST(TextureCook, CookedFilesCarryTheirMetadata){
    CookBench bench("cook-meta");
    const fs::path file = bench.source("ui", 100);
    TextureImportSettings settings = cookSettings(TextureImportType::UI, TextureCookQuality::Normal);
    settings.maxSize = 64;
    const TextureCookResult result = bench.cook(file, settings, TextureFamily::Mobile);
    ASSERT_TRUE(result.ok) << result.error;
    const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
    Ktx2Info info;
    std::string error;
    ASSERT_TRUE(Ktx2::parseInfo(bytes, bytes.size(), info, error)) << error;
    EXPECT_EQ(info.keyValues.at("JE.logical"), "100,100");
    EXPECT_EQ(info.keyValues.at("JE.type"), "ui");
    EXPECT_NE(info.keyValues.at("JE.flags").find("alpha"), std::string::npos);
    EXPECT_EQ(info.format, GpuTextureFormat::ASTC_6x6);
    EXPECT_TRUE(info.srgb);
    EXPECT_EQ(info.levelCount, 1u);   // UI: no mips
    EXPECT_EQ(result.record.width, 64);
    EXPECT_EQ(result.record.logicalWidth, 100);
    EXPECT_EQ(result.record.flags & TEXTURE_FLAG_STREAMABLE, 0u);
    // the record survives the cache
    TextureCookRecord record;
    ASSERT_TRUE(bench.cache.load(result.record.key, record));
    EXPECT_EQ(record.format, "ASTC_6x6");
    EXPECT_EQ(record.diskBytes, bytes.size());
}

TEST(TextureCook, CubeCrossesCookSixFacesAndACpuCopy){
    CookBench bench("cook-cube");
    // a 4:3 horizontal cross of a 32 px face, each face its own colour
    const int face = 32;
    CorpusImage cross;
    cross.name = "cross";
    cross.width = face * 4;
    cross.height = face * 3;
    cross.rgba.assign((size_t)cross.width * cross.height * 4, 0);
    const int cells[6][2] = {{2, 1}, {0, 1}, {1, 0}, {1, 2}, {1, 1}, {3, 1}};   // +X -X +Y -Y +Z -Z
    for (int f = 0; f < 6; f++)
        for (int y = 0; y < face; y++)
            for (int x = 0; x < face; x++){
                uint8_t* p = &cross.rgba[(((size_t)cells[f][1] * face + y) * cross.width + cells[f][0] * face + x) * 4];
                p[0] = (uint8_t)(40 * f);
                p[1] = (uint8_t)(255 - 40 * f);
                p[2] = (uint8_t)(x * 8);
                p[3] = 255;
            }
    const fs::path file = writeCorpusImage(cross, bench.scratch.path / "src");
    TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    settings.shape = TextureShape::Cube;
    const TextureCookResult result = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.record.faces, 6);
    EXPECT_EQ(result.record.width, face);
    EXPECT_GT(result.record.cpuBytes, 0u);
    EXPECT_NE(result.record.flags & TEXTURE_FLAG_CUBE, 0u);
    std::vector<uint8_t> cpu;
    ASSERT_TRUE(bench.cache.readArtifact(result.record.key, cpu, ".cpu.ktx2"));
    Ktx2Info info;
    std::string error;
    ASSERT_TRUE(Ktx2::parseInfo(cpu, cpu.size(), info, error)) << error;
    EXPECT_EQ(info.format, GpuTextureFormat::RGBA8);
    EXPECT_EQ(info.faces, 6u);
}

// #995: a face of a six-file sky keeps its block-compressed GPU cook and carries the one-face
// RGBA8 copy IBL reads, under its own key; the same face without the flag has no copy
TEST(TextureCook, SkyFacesKeepTheirFormatAndCarryACpuCopy){
    CookBench bench("cook-sky-face");
    const fs::path file = bench.source("photo", 512);
    const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    const TextureCookResult plain = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(plain.ok) << plain.error;
    EXPECT_EQ(plain.record.cpuBytes, 0u);

    TextureCookRequest request;
    request.source = file;
    request.assetPath = file.filename().generic_string();
    request.settings = settings;
    request.family = TextureFamily::Desktop;
    request.cpuCopy = true;
    const TextureCookResult face = TextureCooker::cook(bench.cache, request, nullptr);
    ASSERT_TRUE(face.ok) << face.error;
    EXPECT_NE(face.record.key, plain.record.key);
    EXPECT_EQ(face.record.format, plain.record.format) << "the GPU format is the settings' own";
    EXPECT_EQ(face.record.faces, 1);
    EXPECT_EQ(face.record.flags & TEXTURE_FLAG_CPU_READABLE, 0u);
    EXPECT_GT(face.record.cpuBytes, 0u);
    std::vector<uint8_t> cpu;
    ASSERT_TRUE(bench.cache.readArtifact(face.record.key, cpu, ".cpu.ktx2"));
    Ktx2Info info;
    std::string error;
    ASSERT_TRUE(Ktx2::parseInfo(cpu, cpu.size(), info, error)) << error;
    EXPECT_EQ(info.format, GpuTextureFormat::RGBA8);
    EXPECT_EQ(info.faces, 1u);
    EXPECT_EQ(info.width, 256u) << "IBL's copy is at most 256 px";
    EXPECT_EQ(info.keyValues.at("JE.flags"), "cpu");
}

TEST(TextureCook, SpecularConvolutionWritesGgxChain){
    // docs/specs/baked-probes-and-indirect.md R27: a cube with Convolution Type Specular cooks every level
    CookBench bench("cook-ggx");
    const int face = 32;
    CorpusImage cross;
    cross.name = "ggx";
    cross.width = face * 4;
    cross.height = face * 3;
    cross.rgba.assign((size_t)cross.width * cross.height * 4, 0);
    const int cells[6][2] = {{2, 1}, {0, 1}, {1, 0}, {1, 2}, {1, 1}, {3, 1}};   // +X -X +Y -Y +Z -Z
    for (int f = 0; f < 6; f++)
        for (int y = 0; y < face; y++)
            for (int x = 0; x < face; x++){
                uint8_t* p = &cross.rgba[(((size_t)cells[f][1] * face + y) * cross.width + cells[f][0] * face + x) * 4];
                const uint8_t v = f == 2 ? 255 : 0;
                p[0] = v;
                p[1] = v;
                p[2] = v;
                p[3] = 255;
            }
    const fs::path file = writeCorpusImage(cross, bench.scratch.path / "src");
    TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
    settings.shape = TextureShape::Cube;
    const TextureCookResult plain = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(plain.ok) << plain.error;
    EXPECT_EQ(plain.record.flags & TEXTURE_FLAG_GGX, 0u);

    settings.convolution = TextureConvolution::Specular;
    const TextureCookResult result = bench.cook(file, settings, TextureFamily::Desktop);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_NE(result.record.key, plain.record.key);
    EXPECT_EQ(result.record.faces, 6);
    EXPECT_EQ(result.record.width, face);
    EXPECT_EQ(result.record.levels, 6);                    // 32 down to 1
    EXPECT_NE(result.record.flags & TEXTURE_FLAG_GGX, 0u);
    EXPECT_NE(result.record.flags & TEXTURE_FLAG_CUBE, 0u);
    EXPECT_EQ(result.record.flags & TEXTURE_FLAG_STREAMABLE, 0u);
    EXPECT_EQ(result.record.cpuBytes, 0u);                 // nothing prefilters it at load
}

TEST(TextureCook, CancelStopsTheEncode){
    CookBench bench("cook-cancel");
    const fs::path file = bench.source("photo", 256);
    const TextureCookResult result = bench.cook(file, cookSettings(TextureImportType::Default, TextureCookQuality::High),
                                                TextureFamily::Mobile, [](){ return true; });
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.cancelled);
    EXPECT_FALSE(bench.cache.has(result.plan.key));
}

// ---- AC4

TEST(TextureEncodeQuality, ColourFloors){
    CookBench bench("cook-quality");
    const std::vector<Floor> floors = {
        {"BC7 H", TextureFamily::Desktop, "BC7", TextureCookQuality::High, 0.0f, 42.0},
        {"BC7 N", TextureFamily::Desktop, "BC7", TextureCookQuality::Normal, 1.0f, 40.0},
        {"BC1", TextureFamily::Desktop, "BC1", TextureCookQuality::Normal, -1.0f, 34.0},
        {"ASTC 4x4", TextureFamily::Mobile, "ASTC_4x4", TextureCookQuality::Normal, -1.0f, 42.0},
        {"ASTC 5x5", TextureFamily::Mobile, "ASTC_5x5", TextureCookQuality::Normal, -1.0f, 39.0},
        {"ASTC 6x6", TextureFamily::Mobile, "ASTC_6x6", TextureCookQuality::Normal, -1.0f, 36.0},
        {"ASTC 8x8", TextureFamily::Mobile, "ASTC_8x8", TextureCookQuality::Normal, -1.0f, 32.0},
        {"ASTC 10x10", TextureFamily::Mobile, "ASTC_10x10", TextureCookQuality::Normal, -1.0f, 29.0},
        {"ETC2 RGB", TextureFamily::AndroidEtc2, "ETC2_RGB8", TextureCookQuality::Normal, -1.0f, 34.0},
        {"ETC1S q128", TextureFamily::Web, "ETC1S", TextureCookQuality::Normal, 128.0f, 31.0},
        {"UASTC λ1", TextureFamily::Web, "UASTC", TextureCookQuality::Normal, 1.0f, 39.0},
    };
    for (const Floor& f : floors){
        double sum = 0.0;
        for (const std::string& name : colourCorpus()){
            const TextureCookResult result = bench.cook(bench.source(name), cookSettings(TextureImportType::Default, f.quality, f.format, f.family, f.rdo), f.family);
            ASSERT_TRUE(result.ok) << f.what << " " << name << ": " << result.error;
            sum += result.record.psnr;
        }
        const double average = sum / (double)colourCorpus().size();
        std::printf("[ quality ] %-10s %6.2f dB (floor %.1f)\n", f.what, average, f.floor);
        EXPECT_GE(average, f.floor) << f.what;
    }
}

TEST(TextureEncodeQuality, UastcTranscodesKeepTheirQuality){
    CookBench bench("cook-uastc");
    double sumBc7 = 0.0, sumAstc = 0.0;
    for (const std::string& name : colourCorpus()){
        const fs::path file = bench.source(name);
        const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::High, "UASTC", TextureFamily::Web, 0.0f);
        const TextureCookResult result = bench.cook(file, settings, TextureFamily::Web);
        ASSERT_TRUE(result.ok) << result.error;
        const PreparedTexture reference = cookReference(file, settings, TextureFamily::Web);
        const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
        for (GpuTextureFormat target : {GpuTextureFormat::BC7, GpuTextureFormat::ASTC_4x4}){
            std::vector<std::vector<uint8_t>> levels;
            int width = 0, height = 0;
            std::string error;
            ASSERT_TRUE(transcodeKtx2(bytes, target, levels, width, height, error)) << error;
            std::vector<uint8_t> rgba;
            ASSERT_TRUE(TextureDecode::decode(target, width, height, levels[0].data(), levels[0].size(), rgba));
            const double psnr = cookPsnr(rgba, reference.faces[0][0].pixels, (size_t)width * height);
            (target == GpuTextureFormat::BC7 ? sumBc7 : sumAstc) += psnr;
        }
    }
    const double count = (double)colourCorpus().size();
    std::printf("[ quality ] UASTC λ0 -> BC7 %.2f dB, -> ASTC 4x4 %.2f dB (floor 41)\n", sumBc7 / count, sumAstc / count);
    EXPECT_GE(sumBc7 / count, 41.0);
    EXPECT_GE(sumAstc / count, 41.0);
}

TEST(TextureEncodeQuality, SingleChannelFloor){
    CookBench bench("cook-bc4");
    const fs::path file = bench.source("mask");
    const TextureCookResult result = bench.cook(file, cookSettings(TextureImportType::SingleChannel, TextureCookQuality::Normal), TextureFamily::Desktop);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.record.format, "BC4");
    std::printf("[ quality ] BC4 %.2f dB (floor 42)\n", result.record.psnr);
    EXPECT_GE(result.record.psnr, 42.0);
}

TEST(TextureEncodeQuality, NormalMapsKeepTheirAngles){
    CookBench bench("cook-normals");
    const fs::path file = bench.source("normal");
    const struct { const char* what; TextureFamily family; std::string format; } cases[] = {
        {"BC5", TextureFamily::Desktop, ""}, {"EAC RG11", TextureFamily::AndroidEtc2, ""},
        {"ASTC 6x6", TextureFamily::Mobile, ""}, {"UASTC λ1", TextureFamily::Web, ""}};
    for (const auto& c : cases){
        const TextureCookResult result = bench.cook(file, cookSettings(TextureImportType::Normal, TextureCookQuality::Normal), c.family);
        ASSERT_TRUE(result.ok) << c.what << ": " << result.error;
        EXPECT_NE(result.record.flags & TEXTURE_FLAG_NORMAL_RG, 0u);
        std::printf("[ quality ] %-9s normals mean %.3f deg, p99 %.3f deg\n", c.what, result.record.normalMeanError, result.record.normalP99Error);
        EXPECT_GT(result.record.normalMeanError, 0.0) << c.what;
        EXPECT_LE(result.record.normalMeanError, 1.5) << c.what;
        EXPECT_LE(result.record.normalP99Error, 6.0) << c.what;
    }
}

TEST(TextureEncodeQuality, HdrStaysWithinThreePercent){
    CookBench bench("cook-hdr");
    const fs::path file = bench.source("sky", 256);
    const struct { const char* what; TextureFamily family; TextureCookQuality quality; } cases[] = {
        {"BC6H", TextureFamily::Desktop, TextureCookQuality::Normal}, {"RGB9E5", TextureFamily::Mobile, TextureCookQuality::Normal}};
    for (const auto& c : cases){
        const TextureCookResult result = bench.cook(file, cookSettings(TextureImportType::HDR, c.quality), c.family);
        ASSERT_TRUE(result.ok) << c.what << ": " << result.error;
        EXPECT_EQ(result.record.format, c.what);
        std::printf("[ quality ] %-6s relative RMSE %.4f\n", c.what, result.record.hdrRelativeRmse);
        EXPECT_GT(result.record.hdrRelativeRmse, 0.0);
        EXPECT_LE(result.record.hdrRelativeRmse, 0.03) << c.what;
    }
}

TEST(TextureEncodeQuality, FoliageTransparentTexelsStayTransparentAfterBc7){
    CookBench bench("cook-foliage");
    const fs::path file = bench.source("foliage");
    for (TextureCookQuality quality : {TextureCookQuality::Low, TextureCookQuality::Normal, TextureCookQuality::High}){
        const TextureImportSettings settings = cookSettings(TextureImportType::Default, quality);
        const TextureCookResult result = bench.cook(file, settings, TextureFamily::Desktop);
        ASSERT_TRUE(result.ok) << result.error;
        ASSERT_EQ(result.record.format, "BC7");
        const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
        GpuTextureFormat format;
        int width = 0, height = 0, faces = 1;
        std::vector<uint8_t> decoded;
        std::string error;
        ASSERT_TRUE(decodeKtx2ForPreview(bytes, 0, format, width, height, faces, decoded, error)) << error;
        const PreparedTexture reference = cookReference(file, settings, TextureFamily::Desktop);
        size_t leaks = 0, transparent = 0;
        for (size_t i = 0; i < (size_t)width * height; i++){
            if (reference.faces[0][0].pixels[i * 4 + 3] == 0){
                transparent++;
                leaks += decoded[i * 4 + 3] != 0 ? 1 : 0;
            }
        }
        EXPECT_GT(transparent, 0u);
        EXPECT_EQ(leaks, 0u) << textureQualityName(quality);
        EXPECT_GE(result.record.psnrAlpha, 40.0) << textureQualityName(quality);
    }
}

// The colour under fully transparent texels is kept by every family's alpha format: bilinear
// sampling at a cutout's edge blends it in (non-premultiplied alpha), so an encoder that treats it
// as free (astcenc's alpha weighting) draws fringes, and the report's RGB PSNR drops to ~13 dB.
TEST(TextureEncodeQuality, ColourUnderTransparentTexelsIsKept){
    CookBench bench("cook-under-alpha");
    const fs::path file = bench.source("foliage");
    for (TextureFamily textureCookFamily : {TextureFamily::Desktop, TextureFamily::Mobile, TextureFamily::AndroidEtc2, TextureFamily::Web}){
        SCOPED_TRACE(textureFamilyName(textureCookFamily));
        const TextureImportSettings settings = cookSettings(TextureImportType::Default, TextureCookQuality::Normal);
        const TextureCookResult result = bench.cook(file, settings, textureCookFamily);
        ASSERT_TRUE(result.ok) << result.error;
        const std::vector<uint8_t> bytes = bench.artifact(result.record.key);
        GpuTextureFormat format;
        int width = 0, height = 0, faces = 1;
        std::vector<uint8_t> decoded;
        std::string error;
        ASSERT_TRUE(decodeKtx2ForPreview(bytes, 0, format, width, height, faces, decoded, error)) << error;
        ASSERT_EQ(format, GpuTextureFormat::RGBA8);
        const PreparedTexture reference = cookReference(file, settings, textureCookFamily);
        ASSERT_EQ(reference.faces[0][0].width, width);
        double squared = 0.0;
        size_t samples = 0;
        for (size_t i = 0; i < (size_t)width * height; i++){
            const uint8_t* source = &reference.faces[0][0].pixels[i * 4];
            if (source[3] != 0)
                continue;
            for (int c = 0; c < 3; c++){
                const double d = (double)decoded[i * 4 + c] - source[c];
                squared += d * d;
            }
            samples += 3;
        }
        ASSERT_GT(samples, 0u);
        const double mse = squared / (double)samples;
        const double psnr = mse <= 0.0 ? 100.0 : 10.0 * std::log10(255.0 * 255.0 / mse);
        std::printf("[ quality ] %-12s %-10s RGB under alpha 0: %.2f dB, whole texture %.2f dB\n", textureFamilyName(textureCookFamily),
                    result.record.format.c_str(), psnr, result.record.psnr);
        EXPECT_GE(psnr, 30.0) << result.record.format;
        EXPECT_GE(result.record.psnr, 34.0) << result.record.format;
    }
}

// ---- AC5: R18 (disk) and R17 (VRAM), bits per mip-0 texel with the mips

TEST(TextureEncodeSize, CorpusAveragesMeetTheBudgets){
    CookBench bench("cook-size");
    const double texels = (double)kCookTestSize * kCookTestSize;
    struct Budget { const char* what; TextureFamily family; TextureImportType type; std::string format; float rdo; double disk; double vram; };
    const std::vector<Budget> budgets = {
        {"desktop BC1", TextureFamily::Desktop, TextureImportType::Default, "BC1", -1.0f, 4.8, 5.34},
        {"desktop BC7 RDO λ1 + zstd", TextureFamily::Desktop, TextureImportType::Default, "BC7", 1.0f, 7.5, 10.67},
        {"mobile 6x6 + zstd", TextureFamily::Mobile, TextureImportType::Default, "ASTC_6x6", -1.0f, 4.6, 4.74},
        {"web ETC1S q128", TextureFamily::Web, TextureImportType::Default, "ETC1S", 128.0f, 2.0, 10.67},
        {"web UASTC λ1 + zstd", TextureFamily::Web, TextureImportType::Default, "UASTC", 1.0f, 6.0, 10.67},
    };
    for (const Budget& b : budgets){
        double disk = 0.0, vram = 0.0;
        for (const std::string& name : colourCorpus()){
            const TextureCookResult result = bench.cook(bench.source(name), cookSettings(b.type, TextureCookQuality::Normal, b.format, b.family, b.rdo), b.family);
            ASSERT_TRUE(result.ok) << b.what << ": " << result.error;
            disk += result.record.diskBytes * 8.0 / texels;
            vram += result.record.gpuBytes * 8.0 / texels;
        }
        disk /= (double)colourCorpus().size();
        vram /= (double)colourCorpus().size();
        std::printf("[ size ] %-26s disk %.2f bpt (<= %.2f), VRAM %.2f bpt (<= %.2f)\n", b.what, disk, b.disk, vram, b.vram);
        EXPECT_LE(disk, b.disk) << b.what;
        // R17's figures are the block rates; 512 px is no multiple of 6, so the 6x6 levels round
        // up a column and a row of blocks (2048 px: within 0.5%, TextureCookBench)
        EXPECT_LE(vram, b.vram * 1.025) << b.what;
    }
    // normal maps on the web: UASTC λ1
    const TextureCookResult normal = bench.cook(bench.source("normal"), cookSettings(TextureImportType::Normal, TextureCookQuality::Normal), TextureFamily::Web);
    ASSERT_TRUE(normal.ok) << normal.error;
    const double normalDisk = normal.record.diskBytes * 8.0 / texels;
    std::printf("[ size ] web normal UASTC λ1       disk %.2f bpt (<= 6.00)\n", normalDisk);
    EXPECT_LE(normalDisk, 6.0);
    // R17's mobile mask: 8x8 with mips, 2.67 bits per texel
    const TextureCookResult mask = bench.cook(bench.source("mask"), cookSettings(TextureImportType::SingleChannel, TextureCookQuality::Normal), TextureFamily::Mobile);
    ASSERT_TRUE(mask.ok) << mask.error;
    EXPECT_EQ(mask.record.format, "ASTC_8x8");
    EXPECT_LE(mask.record.gpuBytes * 8.0 / texels, 2.68);
}

// ---- AC6

TEST(TextureCookDeterminism, SameBytesAtAnyConcurrencyAndTwice){
    std::map<std::string, std::vector<uint8_t>> first;
    for (int run = 0; run < 3; run++){
        CookBench bench("cook-determinism-" + std::to_string(run));
        std::map<std::string, TextureCookInputs> inputs;
        std::vector<TextureBatchItem> items;
        for (const std::string& name : corpusNames()){
            const CorpusImage image = corpusImage(name, 8, 8);
            TextureCookInputs in;
            in.assetPath = name;
            in.absolute = bench.source(name, 256);
            in.settings.type = image.type;
            in.hasSettings = true;
            inputs[name] = in;
            for (TextureFamily textureCookFamily : {TextureFamily::Desktop, TextureFamily::Mobile, TextureFamily::AndroidEtc2, TextureFamily::Web}){
                TextureBatchItem item;
                item.assetPath = name;
                item.family = textureCookFamily;
                items.push_back(item);
            }
        }
        // one texture at a time, then eight at once (and again)
        TextureBatchCook::run(bench.cache, TextureProjectSettings(), inputs, items, run == 0 ? 1 : 8, 2ull << 30, nullptr, nullptr);
        for (const TextureBatchItem& item : items){
            const std::string id = item.assetPath + "/" + textureFamilyName(item.family);
            ASSERT_TRUE(item.result.ok) << id << ": " << item.result.error;
            const std::vector<uint8_t> bytes = bench.artifact(item.result.record.key);
            ASSERT_FALSE(bytes.empty()) << id;
            if (run == 0)
                first[id] = bytes;
            else
                EXPECT_TRUE(first[id] == bytes) << id << " differs on run " << run;
        }
    }
}

// a file name that is not UTF-8 is never cooked (it could not be a key of the cache's tables or
// of an export's index.json): it loads from its source; check --textures aborted on one
TEST(TextureCook, NamesThatAreNotUtf8AreNotCooked){
    EXPECT_TRUE(isCookableTexture("textures/photo.png"));
    EXPECT_TRUE(isCookableTexture("textures/caf\xc3\xa9.png"));
    EXPECT_FALSE(isCookableTexture("textures/stal\xe9.png"));
    EXPECT_FALSE(isCookableTexture("textures/notes.txt"));
}

namespace {
    // With no workers a cache miss runs in two jobs: plan and cook. Stop before pumping
    // the swap's decode, even when the plan finds an existing cooked artifact.
    void drainTextureCook(TextureCookQueue& queue, const std::string& path, bool shown){
        for (int stage = 0; stage < 2 && queue.isPending(path, TextureFamily::Desktop); ++stage){
            if (shown) {
                EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 1u) << "cooking " << path;
                EXPECT_FALSE(Engine::isSettledForCapture()) << "cooking " << path;
            }
            jobs::pump(10000.0);
            queue.update();
        }
    }
}

// #1060: a texture copied into assets/ (scp) was read while it was still being written: the cook
// of the half file failed, and the queue kept it Failed although the file was whole a moment
// later. A cook that fails on a file that changed since it read it goes again by itself. With no
// job worker the cook runs only from pump(), so it reads the first half before the second lands.
TEST(TextureCookQueue, ACookThatReadAFileStillBeingWrittenCooksItAgain){
    ensureEngine();
    ScratchDir scratch("cook-still-written");
    const fs::path whole = writeCorpusImage(corpusImage("photo", 64, 64), scratch.path / "src");
    std::vector<char> bytes;
    {
        std::ifstream in(whole, std::ios::binary);
        bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    ASSERT_GT(bytes.size(), 1000u);
    const fs::path root = scratch.path / "project";
    const fs::path file = root / "assets" / "textures" / "wall.png";
    fs::create_directories(file.parent_path());
    std::ofstream(root / "project.yaml") << "name: cookstillwritten\nassetsDir: assets\n";
    const size_t half = bytes.size() / 2;
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), (std::streamsize)half);
    }

    auto project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(root, false));
    project->getAssetIndex().waitUntilReady();
    // the asset readers stop and start with the job system they took
    AssetIOService::instance().stop();
    jobs::shutdown();
    jobs::Config single;
    single.workers = 0;
    jobs::initialize(single);
    AssetIOService::instance().start();

    TextureCookQueue& queue = TextureCookQueue::get();
    queue.attach(project.get());
    const std::string texture = "textures/wall.png";
    queue.request(texture, TextureFamily::Desktop, TextureCookQueue::Selected);
    queue.update();
    const uint64_t decodes = TextureCooker::sourceDecodes();
    jobs::pump(10000.0);
    EXPECT_GT(TextureCooker::sourceDecodes(), decodes) << "the cook read the first half";

    // the copy goes on
    {
        std::ofstream out(file, std::ios::binary | std::ios::app);
        out.write(bytes.data() + half, (std::streamsize)(bytes.size() - half));
    }
    TextureCookState state;
    queue.update(); // take the failed half-file read
    TextureCookQueueTestAccess::expireRereads(queue);
    queue.update(); // only a reread the queue itself scheduled can run
    drainTextureCook(queue, texture, false);
    const bool found = queue.getState(texture, TextureFamily::Desktop, state);
    queue.attach(nullptr);
    AssetIOService::instance().stop();
    jobs::shutdown();
    jobs::initialize(jobs::Config{});
    AssetIOService::instance().start();
    closeProject(*project);
    ASSERT_TRUE(found);
    EXPECT_EQ(state.status, TextureCookStatus::Cooked) << textureCookStatusName(state.status) << ": " << state.error;
}

namespace {
    // the editor's Platform answers the project's assets folder: the same here, so the raw load's
    // path is the cook queue's asset path (restored at the end of the test)
    class CookShownAssetsSystem : public System {
    public:
        std::string assets;
        std::string getAssetPath() override { return assets; }
        int getScreenWidth() override { return 1280; }
        int getScreenHeight() override { return 720; }
    };
}

// #1001: a texture loaded raw (its cook not there yet) shows raw until its cook swaps in. A
// capture of loaded content (Engine::isSettledForCapture: the screenshot, a game test's capture,
// the recorder) waits for it through every step: queued, cooking, its swap decoding, its swap
// decoded but not taken yet. The game does not (getLoadingCount: Play starts on the raw image). A
// cook of a texture nobody shows does not count, and a failed cook of a shown one leaves the count.
// Each step asserts the pending count itself too: this binary draws no frames, so the frame stamp
// of a load another test replaced may hold isSettledForCapture false on its own.
// With no job worker the cooks and the swap run only from pump(): each step is held as long as the
// test needs.
TEST(TextureCookQueue, AShownRawTexturesCookCountsForACaptureUntilItSwapsIn){
    ensureEngine();
    ScratchDir scratch("cook-shown-raw");
    const fs::path root = scratch.path / "project";
    const fs::path textures = root / "assets" / "textures";
    fs::create_directories(textures);
    std::ofstream(root / "project.yaml") << "name: cookshownraw\nassetsDir: assets\n";
    const fs::path wall = writeCorpusImage(corpusImage("photo", 64, 64), scratch.path / "src");
    fs::copy_file(wall, textures / "wall.png");
    fs::copy_file(wall, textures / "unshown.png");

    auto project = std::make_unique<Project>();
    project->setSkipProjectLock(true);
    ASSERT_TRUE(project->loadProject(root, false));
    project->getAssetIndex().waitUntilReady();
    AssetIOService::instance().stop();
    jobs::shutdown();
    jobs::Config single;
    single.workers = 0;
    jobs::initialize(single);
    AssetIOService::instance().start();
    CookShownAssetsSystem assets;
    assets.assets = project->getAssetsPath().string();
    System* previousSystem = SystemTestAccess::swap(&assets);
    const bool asyncLoading = Engine::isAsyncLoading();
    Engine::setAsyncLoading(false);

    TextureCookQueue& queue = TextureCookQueue::get();
    queue.attach(project.get());
    queue.update();   // the project scan: unshown.png (and the others) queued in the background
    // (the pending count itself: the frame stamp of a load another test replaced stays in a binary
    // that draws no frames)
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 0u) << "a cook of a texture nobody shows held a capture";

    // the scene shows wall.png raw (by the path the queue swaps it in by)
    const fs::path shown = project->getAssetsPath() / "textures";
    std::array<std::string, 6> paths;
    paths[0] = (shown / "wall.png").lexically_normal().string();
    const TextureLoadResult raw = TextureDataPool::loadFromFile("p1001-wall", paths, 1);
    ASSERT_EQ(raw.state, ResourceLoadState::Finished) << raw.errorMessage;
    queue.update();
    EXPECT_EQ(TextureDataPool::getLoadingCount(), 0u) << "the game waits for the cook";
    std::string pending;
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(&pending), 1u) << pending;
    EXPECT_NE(pending.find("textures/wall.png"), std::string::npos) << pending;
    EXPECT_FALSE(Engine::isSettledForCapture()) << "queued: the capture would take the raw image";

    // cook it: the update that takes the cook starts the swap (its decode not run yet)
    const uint32_t generation = TextureDataPool::generation("p1001-wall");
    TextureCookState state;
    drainTextureCook(queue, "textures/wall.png", true);
    ASSERT_TRUE(queue.getState("textures/wall.png", TextureFamily::Desktop, state));
    ASSERT_EQ(state.status, TextureCookStatus::Cooked) << state.error;
    EXPECT_EQ(TextureDataPool::generation("p1001-wall"), generation) << "swapped in already: the case shows nothing";
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 1u) << "the swap is decoding";
    EXPECT_FALSE(Engine::isSettledForCapture()) << "the swap is decoding";
    // its decode done, not taken yet
    jobs::pump(10000.0);
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 1u) << "the swap is decoded, the next update takes it";
    EXPECT_FALSE(Engine::isSettledForCapture()) << "the swap is decoded, the next update takes it";
    queue.update();
    EXPECT_GT(TextureDataPool::generation("p1001-wall"), generation) << "the cook never swapped in";
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 0u);

    // a shown texture whose cook fails leaves the count (the capture shows what it can); a file
    // the scan never saw, so no background cook failed it first
    std::ofstream(shown / "broken.png", std::ios::binary) << "not a png at all";
    paths[0] = (shown / "broken.png").lexically_normal().string();
    (void)TextureDataPool::loadFromFile("p1001-broken", paths, 1);
    queue.update();
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 1u);
    drainTextureCook(queue, "textures/broken.png", false);
    EXPECT_TRUE(queue.getState("textures/broken.png", TextureFamily::Desktop, state));
    EXPECT_EQ(state.status, TextureCookStatus::Failed);
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 0u) << "a failed cook held the capture";

    queue.attach(nullptr);
    EXPECT_EQ(TextureDataPool::getPendingReplacementCount(), 0u);
    TextureDataPool::remove("p1001-wall");
    TextureDataPool::remove("p1001-broken");
    Engine::setAsyncLoading(asyncLoading);
    SystemTestAccess::swap(previousSystem);
    AssetIOService::instance().stop();
    jobs::shutdown();
    jobs::initialize(jobs::Config{});
    AssetIOService::instance().start();
    closeProject(*project);
}

}  // namespace TextureCookTest_cpp
