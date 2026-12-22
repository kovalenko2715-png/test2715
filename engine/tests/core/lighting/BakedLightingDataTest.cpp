// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// docs/specs/S105-baked-dynamic-lighting.md §6.3, R24, R83, R85, R86 (AC24): the .lightbake file,
// the cook's player form, entity remapping and the settings' allowed values; and its version 2
// (docs/specs/baked-probes-and-indirect.md §6.3, R60, R61: AC2)

#include "TempDir.h"
#include "lighting/BakedLightingData.h"

#include <gtest/gtest.h>

#include "zstd.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace BakedLightingDataTest_cpp {

using namespace jasperengine;

namespace baked_lighting_data_test {

    // the editor's compressor (editor/cook/LightBakeCook.cpp): the engine links only zstd's
    // decoder, these tests link the encoder too
    bool testZstd(std::span<const uint8_t> raw, std::vector<uint8_t>& packed) {
        packed.resize(ZSTD_compressBound(raw.size()));
        const size_t size = ZSTD_compress(packed.data(), packed.size(), raw.data(), raw.size(), 3);
        if (ZSTD_isError(size)) return false;
        packed.resize(size);
        return true;
    }

    BakedLight light(Entity entity, int channel, int depthTile) {
        BakedLight l;
        l.entity = entity;
        l.position = Vector3(1.0f * entity, 2.0f, -3.5f);
        l.range = 8.0f + entity;
        l.sourceRadius = 0.25f;
        l.softShadows = entity % 2 == 0;
        l.bounce = channel == 0;
        l.spot = entity == 30;
        l.direction = Vector3(0.0f, -1.0f, 0.0f);
        l.outerConeCos = 0.5f;
        l.maskChannel = channel;
        l.bounceChannel = channel == 0 ? 1 : -1;
        l.depthTile = depthTile;
        l.bounceScale = channel == 0 ? 0.75f : 0.0f;
        l.texels = 100u + entity;
        l.meanCoverage = 0.5f;
        l.receivers = 2;
        return l;
    }

    BakedReceiver receiver(Entity entity, int x, std::vector<BakedReceiverLight> lights) {
        BakedReceiver r;
        r.entity = entity;
        r.submesh = entity % 3;
        for (int i = 0; i < 16; i++) r.worldTransform[i] = i % 5 == 0 ? 1.0f : 0.1f * i;
        r.page = 0;
        r.x = x;
        r.y = 0;
        r.size = 4;
        r.lights = std::move(lights);
        return r;
    }

    // Three lights (one overflowed), two receivers, a mask layer and a bounce layer, four depth tiles
    BakedLightingData sample() {
        BakedLightingData data;
        data.settings.texelsPerMeter = 12.5f;
        data.settings.maxAtlasSize = 512;
        data.settings.maskChannels = 4;
        data.settings.bounceChannels = 4;
        data.settings.bounceSamples = 64;
        data.settings.depthTileSize = 32;
        data.quality = LightBakeQuality::PREVIEW;
        data.bakedAt = 1764400000;
        data.pageSize = 16;
        data.pageCount = 1;
        data.maskLayersPerPage = 1;
        data.bounceLayersPerPage = 1;
        data.lights = {light(10, 0, 0), light(20, 1, 1), light(30, -1, -1)};
        data.lights[2].state = LightBakeState::OVERFLOWED;
        data.receivers = {receiver(100, 0, {{0, 255}, {1, 128}}), receiver(101, 8, {{1, 7}, {2, 0}})};
        data.layers.resize(static_cast<size_t>(data.layerCount()) * 16 * 16 * 4);
        for (size_t i = 0; i < data.layers.size(); i++) data.layers[i] = static_cast<uint8_t>((i * 7) & 255);
        data.depthAtlasSize = 68;
        data.depthTileSize = 32;
        data.depth.resize(68 * 68);
        for (size_t i = 0; i < data.depth.size(); i++) data.depth[i] = static_cast<uint16_t>(0x3C00 - (i % 1024));
        data.contributors = {{100, 0x1111222233334444ull}, {101, 0x5555666677778888ull}, {102, 1}};
        data.settingsHash = 0xABCDEF0123456789ull;
        return data;
    }

    void expectSame(const BakedLightingData& a, const BakedLightingData& b, bool editorParts) {
        EXPECT_EQ(a.settings, b.settings);
        EXPECT_EQ(a.quality, b.quality);
        EXPECT_EQ(a.bakedAt, b.bakedAt);
        EXPECT_EQ(a.pageSize, b.pageSize);
        EXPECT_EQ(a.pageCount, b.pageCount);
        EXPECT_EQ(a.maskLayersPerPage, b.maskLayersPerPage);
        EXPECT_EQ(a.bounceLayersPerPage, b.bounceLayersPerPage);
        ASSERT_EQ(a.lights.size(), b.lights.size());
        for (size_t i = 0; i < a.lights.size(); i++) {
            const BakedLight& x = a.lights[i];
            const BakedLight& y = b.lights[i];
            EXPECT_EQ(x.entity, y.entity);
            EXPECT_EQ(x.position, y.position);
            EXPECT_EQ(x.range, y.range);
            EXPECT_EQ(x.sourceRadius, y.sourceRadius);
            EXPECT_EQ(x.softShadows, y.softShadows);
            EXPECT_EQ(x.bounce, y.bounce);
            EXPECT_EQ(x.spot, y.spot);
            EXPECT_EQ(x.direction, y.direction);
            EXPECT_EQ(x.outerConeCos, y.outerConeCos);
            EXPECT_EQ(x.maskChannel, y.maskChannel);
            EXPECT_EQ(x.bounceChannel, y.bounceChannel);
            EXPECT_EQ(x.depthTile, y.depthTile);
            EXPECT_EQ(x.bounceScale, y.bounceScale);
            EXPECT_EQ(x.state, y.state);
            if (editorParts) {
                EXPECT_EQ(x.texels, y.texels);
                EXPECT_EQ(x.meanCoverage, y.meanCoverage);
                EXPECT_EQ(x.receivers, y.receivers);
            }
        }
        ASSERT_EQ(a.receivers.size(), b.receivers.size());
        for (size_t i = 0; i < a.receivers.size(); i++) {
            const BakedReceiver& x = a.receivers[i];
            const BakedReceiver& y = b.receivers[i];
            EXPECT_EQ(x.entity, y.entity);
            EXPECT_EQ(x.submesh, y.submesh);
            EXPECT_EQ(0, std::memcmp(x.worldTransform, y.worldTransform, sizeof(x.worldTransform)));
            EXPECT_EQ(x.page, y.page);
            EXPECT_EQ(x.x, y.x);
            EXPECT_EQ(x.y, y.y);
            EXPECT_EQ(x.size, y.size);
            ASSERT_EQ(x.lights.size(), y.lights.size());
            for (size_t j = 0; j < x.lights.size(); j++) {
                EXPECT_EQ(x.lights[j].light, y.lights[j].light);
                EXPECT_EQ(x.lights[j].meanCoverage, y.lights[j].meanCoverage);
            }
        }
        EXPECT_EQ(a.layers, b.layers);
        EXPECT_EQ(a.depthAtlasSize, b.depthAtlasSize);
        EXPECT_EQ(a.depthTileSize, b.depthTileSize);
        EXPECT_EQ(a.depth, b.depth);
        if (editorParts) {
            ASSERT_EQ(a.contributors.size(), b.contributors.size());
            for (size_t i = 0; i < a.contributors.size(); i++) {
                EXPECT_EQ(a.contributors[i].entity, b.contributors[i].entity);
                EXPECT_EQ(a.contributors[i].hash, b.contributors[i].hash);
            }
            EXPECT_EQ(a.settingsHash, b.settingsHash);
        }
    }

    std::vector<uint8_t> encoded(const BakedLightingData& data, bakedlighting::FileForm form, bakedlighting::PayloadCompressor compress) {
        std::vector<uint8_t> bytes;
        std::string error;
        EXPECT_TRUE(bakedlighting::encode(data, form, compress, bytes, error)) << error;
        return bytes;
    }

    std::vector<uint32_t> lightIndices(const BakedReceiver& receiver) {
        std::vector<uint32_t> indices;
        for (const BakedReceiverLight& entry : receiver.lights) indices.push_back(entry.light);
        return indices;
    }

}
using namespace baked_lighting_data_test;

// Everything a bake holds reads back, compressed or raw, and the bytes are a pure function of the
// data (R24): the same data, and the data read back, encode to the same bytes
TEST(BakedLightingDataTest, RoundTrip) {
    const BakedLightingData data = sample();
    for (bakedlighting::PayloadCompressor compress : {&testZstd, static_cast<bakedlighting::PayloadCompressor>(nullptr)}) {
        const std::vector<uint8_t> bytes = encoded(data, bakedlighting::FileForm::Editor, compress);
        ASSERT_GE(bytes.size(), 12u);
        EXPECT_EQ(0, std::memcmp(bytes.data(), "JLBK", 4)) << "the magic reads JLBK";
        BakedLightingData read;
        std::string error;
        ASSERT_TRUE(bakedlighting::decode(bytes, read, error)) << error;
        expectSame(data, read, true);
        EXPECT_EQ(encoded(data, bakedlighting::FileForm::Editor, compress), bytes);
        EXPECT_EQ(encoded(read, bakedlighting::FileForm::Editor, compress), bytes);
    }
    EXPECT_LT(encoded(data, bakedlighting::FileForm::Editor, &testZstd).size(), encoded(data, bakedlighting::FileForm::Editor, nullptr).size());

    // an empty bake (no receivers, no atlas) is a valid file too
    BakedLightingData empty;
    BakedLightingData read = sample();
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(encoded(empty, bakedlighting::FileForm::Editor, &testZstd), read, error)) << error;
    EXPECT_TRUE(read.empty());
    EXPECT_TRUE(read.layers.empty());
}

// R14, R38: a bake without receivers (no page, no layer) keeps its lights' depth tiles, and no
// light may name a channel there
TEST(BakedLightingDataTest, NoReceiversRoundTrip) {
    BakedLightingData data;
    data.depthTileSize = 32;
    data.depthAtlasSize = 68;
    data.depth.assign(68u * 68u, 0x3C00);
    data.lights = {light(10, -1, 0), light(11, -1, 1)};
    for (BakedLight& l : data.lights) l.bounceChannel = -1;
    std::string error;
    ASSERT_TRUE(bakedlighting::validate(data, error)) << error;
    BakedLightingData read;
    ASSERT_TRUE(bakedlighting::decode(encoded(data, bakedlighting::FileForm::Editor, &testZstd), read, error)) << error;
    expectSame(data, read, true);
    EXPECT_EQ(read.pageCount, 0);
    EXPECT_TRUE(read.layers.empty());

    // a channel with no page to hold it is refused, whatever the layers per page say
    data.maskLayersPerPage = 1;
    data.lights[0].maskChannel = 0;
    EXPECT_FALSE(bakedlighting::validate(data, error));
    EXPECT_NE(error.find("mask channel 0 of 0"), std::string::npos) << error;
}

TEST(BakedLightingDataTest, NewerVersionRefusedWithBothVersions) {
    std::vector<uint8_t> bytes = encoded(sample(), bakedlighting::FileForm::Editor, &testZstd);
    bytes[4] = static_cast<uint8_t>(BakedLightingData::VERSION + 1);
    BakedLightingData read = sample();
    read.pageCount = 7;
    std::string error;
    EXPECT_FALSE(bakedlighting::decode(bytes, read, error));
    EXPECT_NE(error.find("version " + std::to_string(BakedLightingData::VERSION + 1)), std::string::npos) << error;
    EXPECT_NE(error.find("version " + std::to_string(BakedLightingData::VERSION)), std::string::npos) << error;
    EXPECT_EQ(read.pageCount, 7) << "a refused file leaves the data alone";
}

// R86: a player's file has no contributor hashes, settings hash or per-light statistics, and keeps
// everything the runtime reads
TEST(BakedLightingDataTest, CookStripsEditorOnlyParts) {
    const BakedLightingData data = sample();
    const std::vector<uint8_t> editor = encoded(data, bakedlighting::FileForm::Editor, &testZstd);
    const std::vector<uint8_t> player = encoded(data, bakedlighting::FileForm::Player, &testZstd);
    EXPECT_LT(player.size(), editor.size());
    BakedLightingData read;
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(player, read, error)) << error;
    expectSame(data, read, false);
    EXPECT_TRUE(read.contributors.empty());
    EXPECT_EQ(read.settingsHash, 0u);
    for (const BakedLight& l : read.lights) {
        EXPECT_EQ(l.texels, 0u);
        EXPECT_EQ(l.meanCoverage, 0.0f);
        EXPECT_EQ(l.receivers, 0u);
    }
    EXPECT_EQ(encoded(read, bakedlighting::FileForm::Player, &testZstd), player) << "the player form of a player file is itself";
}

// R85: a load that renumbers the scene's entities resolves every key through the same map
TEST(BakedLightingDataTest, KeysResolveThroughAnEntityRemap) {
    BakedLightingData data = sample();
    bakedlighting::remapEntities(data, {{10, 11}, {20, 21}, {30, 31}, {100, 200}, {101, 201}, {102, 202}});
    ASSERT_EQ(data.lights.size(), 3u);
    EXPECT_EQ(data.lights[0].entity, 11u);
    EXPECT_EQ(data.lights[1].entity, 21u);
    EXPECT_EQ(data.lights[2].entity, 31u);
    ASSERT_EQ(data.receivers.size(), 2u);
    EXPECT_EQ(data.receivers[0].entity, 200u);
    EXPECT_EQ(data.receivers[1].entity, 201u);
    EXPECT_EQ(lightIndices(data.receivers[1]), (std::vector<uint32_t>{1, 2})) << "the lists keep their lights";
    ASSERT_EQ(data.contributors.size(), 3u);
    EXPECT_EQ(data.contributors[2].entity, 202u);
    std::string error;
    EXPECT_TRUE(bakedlighting::validate(data, error)) << error;
}

// R85: an entry whose entity the load does not have is dropped, and the receivers' lists follow
TEST(BakedLightingDataTest, MissingEntityIgnored) {
    BakedLightingData data = sample();
    bakedlighting::remapEntities(data, {{10, 10}, {30, 30}, {100, 100}, {102, 102}});
    ASSERT_EQ(data.lights.size(), 2u);
    EXPECT_EQ(data.lights[0].entity, 10u);
    EXPECT_EQ(data.lights[1].entity, 30u);
    ASSERT_EQ(data.receivers.size(), 1u);
    EXPECT_EQ(data.receivers[0].entity, 100u);
    EXPECT_EQ(lightIndices(data.receivers[0]), (std::vector<uint32_t>{0})) << "light 20's entry is gone";
    ASSERT_EQ(data.contributors.size(), 2u);
    EXPECT_EQ(data.contributors[1].entity, 102u);
    std::string error;
    EXPECT_TRUE(bakedlighting::validate(data, error)) << error;
}

// R86: dropping lights gives what a bake without their entries would: the same atlas, their
// entries gone, every list re-indexed
TEST(BakedLightingDataTest, DroppedLightsLeaveWhatABakeWithoutThemGives) {
    BakedLightingData data = sample();
    EXPECT_EQ(bakedlighting::dropLights(data, {20, 999}), (std::vector<Entity>{20}));

    BakedLightingData expected = sample();
    expected.lights = {light(10, 0, 0), light(30, -1, -1)};
    expected.lights[1].state = LightBakeState::OVERFLOWED;
    expected.receivers[0].lights = {{0, 255}};
    expected.receivers[1].lights = {{1, 0}};
    expectSame(expected, data, true);
    EXPECT_TRUE(bakedlighting::dropLights(data, {}).empty());
}

// Truncated or corrupt input is refused with a reason, never read past its end (the sanitizer
// suites run this) nor taken with an index out of range
TEST(BakedLightingDataTest, TruncatedFileRefused) {
    for (bakedlighting::PayloadCompressor compress : {&testZstd, static_cast<bakedlighting::PayloadCompressor>(nullptr)}) {
        const std::vector<uint8_t> bytes = encoded(sample(), bakedlighting::FileForm::Editor, compress);
        // every cut through the header and records, and a stride through the payload
        for (size_t size = 0; size < bytes.size(); size += size < 1024 ? 1 : 97) {
            BakedLightingData read;
            std::string error;
            EXPECT_FALSE(bakedlighting::decode(std::span<const uint8_t>(bytes.data(), size), read, error)) << size;
            EXPECT_FALSE(error.empty()) << size;
        }
        std::vector<uint8_t> longer = bytes;
        longer.push_back(0);
        BakedLightingData read;
        std::string error;
        EXPECT_FALSE(bakedlighting::decode(longer, read, error));
    }
}

TEST(BakedLightingDataTest, CorruptFileRefused) {
    const std::vector<uint8_t> bytes = encoded(sample(), bakedlighting::FileForm::Editor, &testZstd);
    auto refused = [](std::vector<uint8_t> file, const char* what) {
        BakedLightingData read;
        std::string error;
        EXPECT_FALSE(bakedlighting::decode(file, read, error)) << what;
        EXPECT_FALSE(error.empty()) << what;
        return error;
    };
    std::vector<uint8_t> file = bytes;
    file[0] = 'X';
    EXPECT_NE(refused(file, "magic").find("magic"), std::string::npos);
    file = bytes;
    std::memset(file.data() + 4, 0, 4);
    refused(file, "version 0");
    file = bytes;
    file[8] = 0xFF;
    refused(file, "unknown flags");

    // the atlas's numbers: offsets after the 12-byte header, 4 x f32/i32 of settings... (see the
    // layout in BakedLightingData.h): settings 6 x 4, quality 1, bake time 8, then the atlas
    const size_t atlas = 12 + 24 + 1 + 8;
    file = bytes;
    file[atlas] = 15;   // page size 15: not a power of two
    refused(file, "page size");
    file = bytes;
    file[atlas + 4] = 9;    // nine pages
    refused(file, "page count");
    file = bytes;
    file[atlas + 8] = 5;    // five mask layers a page
    refused(file, "mask layers");

    // a count far past the bytes left is refused before anything is allocated (version 2: the light
    // count follows the atlas's 24 bytes and the 38 of the probes' and indirect settings and layers)
    const size_t lightCount = atlas + 24 + 38;
    file = bytes;
    file[lightCount + 3] = 0x7F;
    refused(file, "light count");

    // a receiver naming a light that is not there, and a light on a channel that is not there
    {
        BakedLightingData data = sample();
        data.receivers[0].lights[0].light = 3;
        std::string error;
        std::vector<uint8_t> out;
        EXPECT_FALSE(bakedlighting::encode(data, bakedlighting::FileForm::Editor, nullptr, out, error)) << "never written";
        EXPECT_FALSE(bakedlighting::validate(data, error));
        data = sample();
        data.lights[0].maskChannel = 4;
        EXPECT_FALSE(bakedlighting::validate(data, error));
        data = sample();
        data.receivers[1].x = 12;
        EXPECT_FALSE(bakedlighting::validate(data, error)) << "a block past its page";
        data = sample();
        data.layers.pop_back();
        EXPECT_FALSE(bakedlighting::validate(data, error));
    }

    // the payload's zstd frame damaged
    file = bytes;
    for (size_t i = file.size() - 16; i < file.size(); i++) file[i] ^= 0x5A;
    refused(file, "zstd");

    // every single byte flipped in turn: refused or read, never a crash or an over-read
    for (size_t i = 0; i < bytes.size(); i++) {
        file = bytes;
        file[i] ^= 0xA5;
        BakedLightingData read;
        std::string error;
        if (bakedlighting::decode(file, read, error)) {
            EXPECT_TRUE(bakedlighting::validate(read, error)) << i << ": " << error;
        }
    }
}

// S03: the writer goes through the atomic write, and leaves an unchanged file alone; the loader
// reads it through the engine's file IO
TEST(BakedLightingDataTest, WrittenFileLoads) {
    test::TempDir dir;
    const std::filesystem::path file = dir.file("Main/LightBake-Main.lightbake");
    const BakedLightingData data = sample();
    std::string error;
    ASSERT_TRUE(bakedlighting::writeFile(file, data, bakedlighting::FileForm::Editor, &testZstd, error)) << error;
    const auto written = std::filesystem::last_write_time(file);
    ASSERT_TRUE(bakedlighting::writeFile(file, data, bakedlighting::FileForm::Editor, &testZstd, error)) << error;
    EXPECT_EQ(std::filesystem::last_write_time(file), written) << "the same bytes leave the file untouched";

    BakedLightingData read;
    ASSERT_TRUE(bakedlighting::loadFile(file.generic_string(), read, error)) << error;
    expectSame(data, read, true);
    EXPECT_FALSE(bakedlighting::loadFile((dir.path() / "missing.lightbake").generic_string(), read, error));
    EXPECT_NE(error.find("missing.lightbake"), std::string::npos) << error;
}

// R83: the settings take only their allowed values; a setter keeps the nearest
TEST(BakedLightingDataTest, SettingsTakeOnlyAllowedValues) {
    using namespace bakedlighting;
    EXPECT_EQ(settingProblem("texels_per_meter", 1.0), "");
    EXPECT_EQ(settingProblem("bake_texels_per_meter", 256.0), "");
    EXPECT_EQ(settingProblem("texels_per_meter", 0.5), "1 to 256");
    EXPECT_EQ(settingProblem("texels_per_meter", 300.0), "1 to 256");
    EXPECT_EQ(settingProblem("max_atlas_size", 2048.0), "");
    EXPECT_EQ(settingProblem("bake_max_atlas_size", 3000.0), "512, 1024, 2048 or 4096");
    EXPECT_EQ(settingProblem("mask_channels", 12.0), "");
    EXPECT_EQ(settingProblem("mask_channels", 6.0), "4, 8, 12 or 16");
    EXPECT_EQ(settingProblem("bounce_channels", 0.0), "");
    EXPECT_EQ(settingProblem("bounce_channels", 2.0), "0, 4 or 8");
    EXPECT_EQ(settingProblem("bounce_samples", 16.0), "");
    EXPECT_EQ(settingProblem("bounce_samples", 15.0), "an integer from 16 to 256");
    EXPECT_EQ(settingProblem("bounce_samples", 32.5), "an integer from 16 to 256");
    EXPECT_EQ(settingProblem("depth_tile_size", 128.0), "");
    EXPECT_EQ(settingProblem("depth_tile_size", 96.0), "32, 64 or 128");
    EXPECT_EQ(settingProblem("shadow_distance", 1.0), "not a bake setting");

    EXPECT_EQ(snapTexelsPerMeter(0.0f), 1.0f);
    EXPECT_EQ(snapTexelsPerMeter(1000.0f), 256.0f);
    EXPECT_EQ(snapTexelsPerMeter(std::nanf("")), BakedLightingSettings().texelsPerMeter);
    EXPECT_EQ(snapMaxAtlasSize(3000), 2048);
    EXPECT_EQ(snapMaxAtlasSize(100000), 4096);
    EXPECT_EQ(snapMaskChannels(9), 8);
    EXPECT_EQ(snapBounceChannels(-3), 0);
    EXPECT_EQ(snapBounceSamples(1000), 256);
    EXPECT_EQ(snapDepthTileSize(1), 32);

    // docs/specs/baked-probes-and-indirect.md R1, R10, R23
    EXPECT_EQ(settingProblem("indirect", 1.0), "");
    EXPECT_EQ(settingProblem("indirect", 2.0), "true or false");
    EXPECT_EQ(settingProblem("indirect_bounces", 4.0), "");
    EXPECT_EQ(settingProblem("indirect_bounces", 5.0), "an integer from 0 to 4");
    EXPECT_EQ(settingProblem("sky_samples", 1024.0), "");
    EXPECT_EQ(settingProblem("sky_samples", 8.0), "an integer from 16 to 1024");
    EXPECT_EQ(settingProblem("indirect_resolution", 0.5), "");
    EXPECT_EQ(settingProblem("indirect_resolution", 40.0), "0.5 to 32");
    EXPECT_EQ(settingProblem("probe_spacing", 16.0), "");
    EXPECT_EQ(settingProblem("bake_probe_spacing", 0.25), "0.5 to 16");
    EXPECT_EQ(settingProblem("max_probes", 64.0), "");
    EXPECT_EQ(settingProblem("max_probes", 20000.0), "an integer from 64 to 16384");
    EXPECT_EQ(settingProblem("reflection_bounces", 3.0), "");
    EXPECT_EQ(settingProblem("reflection_bounces", 0.0), "an integer from 1 to 3");
    EXPECT_EQ(snapIndirectBounces(9), 4);
    EXPECT_EQ(snapSkySamples(1), 16);
    EXPECT_EQ(snapIndirectResolution(100.0f), 32.0f);
    EXPECT_EQ(snapProbeSpacing(0.1f), 0.5f);
    EXPECT_EQ(snapMaxProbes(1), 64);
    EXPECT_EQ(snapReflectionBounces(7), 3);
    LightProbeBakeMode mode = LightProbeBakeMode::OFF;
    EXPECT_TRUE(lightProbeBakeModeFromName("groups", mode));
    EXPECT_EQ(mode, LightProbeBakeMode::GROUPS);
    EXPECT_FALSE(lightProbeBakeModeFromName("on", mode));
    EXPECT_STREQ(lightProbeBakeModeName(LightProbeBakeMode::AUTO), "auto");
}

namespace baked_lighting_data_test {

    // sample() with everything version 2 adds: an indirect layer, probes, reflection probes, hashes
    BakedLightingData sampleVersion2() {
        BakedLightingData data = sample();
        data.settings.indirect = true;
        data.settings.indirectBounces = 3;
        data.settings.skySamples = 256;
        data.settings.indirectResolution = 2.5f;
        data.settings.lightProbes = LightProbeBakeMode::AUTO;
        data.settings.probeSpacing = 1.5f;
        data.settings.maxProbes = 512;
        data.settings.reflectionBounces = 2;
        data.indirectLayersPerPage = 1;
        data.bounceColourLayersPerPage = 1;
        data.indirectScale = 1.75f;
        data.layers.resize(static_cast<size_t>(data.layerCount()) * 16 * 16 * 4);
        for (size_t i = 0; i < data.layers.size(); i++) data.layers[i] = static_cast<uint8_t>((i * 13) & 255);
        for (int p = 0; p < 3; p++) {
            BakedLightProbe probe;
            probe.position = Vector3(1.0f * p, 2.0f, 3.0f);
            for (int c = 0; c < 3; c++) probe.sh[c] = Vector4(0.1f * c, -0.2f, 0.3f * p, 0.5f + c);
            probe.skyVisibility = 0.25f * p;
            probe.group = p == 2;
            data.probes.push_back(probe);
        }
        data.probeSpacing = 1.5f;
        data.reflectionProbes = {{200, Vector3(1.0f, 2.0f, 3.0f), 0x1234ull, 128, "Main/Main/ReflectionProbe-200.png"},
                                 {201, Vector3(-1.0f, 0.5f, 0.0f), 0x5678ull, 64, "Main/Main/ReflectionProbe-201.png"}};
        data.captureHash = 0xC0FFEEull;
        data.materials = {{100, 0xAAAAull}, {101, 0xBBBBull}};
        data.ambientHash = 0x77ull;
        data.bakeSeconds = 3.25;
        data.probesDropped = 4;
        data.probesPruned = 9;
        return data;
    }

    void expectSameVersion2(const BakedLightingData& a, const BakedLightingData& b, bool editorParts) {
        expectSame(a, b, editorParts);
        EXPECT_EQ(a.indirectLayersPerPage, b.indirectLayersPerPage);
        EXPECT_EQ(a.bounceColourLayersPerPage, b.bounceColourLayersPerPage);
        EXPECT_EQ(a.indirectScale, b.indirectScale);
        ASSERT_EQ(a.probes.size(), b.probes.size());
        for (size_t i = 0; i < a.probes.size(); i++) {
            EXPECT_EQ(a.probes[i].position, b.probes[i].position);
            for (int c = 0; c < 3; c++) EXPECT_EQ(a.probes[i].sh[c], b.probes[i].sh[c]);
            EXPECT_EQ(a.probes[i].skyVisibility, b.probes[i].skyVisibility);
            EXPECT_EQ(a.probes[i].group, b.probes[i].group);
        }
        EXPECT_EQ(a.probeSpacing, b.probeSpacing);
        ASSERT_EQ(a.reflectionProbes.size(), b.reflectionProbes.size());
        for (size_t i = 0; i < a.reflectionProbes.size(); i++) {
            EXPECT_EQ(a.reflectionProbes[i].entity, b.reflectionProbes[i].entity);
            EXPECT_EQ(a.reflectionProbes[i].position, b.reflectionProbes[i].position);
            EXPECT_EQ(a.reflectionProbes[i].inputsHash, b.reflectionProbes[i].inputsHash);
            EXPECT_EQ(a.reflectionProbes[i].resolution, b.reflectionProbes[i].resolution);
            EXPECT_EQ(a.reflectionProbes[i].texture, b.reflectionProbes[i].texture);
        }
        EXPECT_EQ(a.captureHash, b.captureHash);
        if (editorParts) {
            ASSERT_EQ(a.materials.size(), b.materials.size());
            for (size_t i = 0; i < a.materials.size(); i++) {
                EXPECT_EQ(a.materials[i].entity, b.materials[i].entity);
                EXPECT_EQ(a.materials[i].hash, b.materials[i].hash);
            }
            EXPECT_EQ(a.ambientHash, b.ambientHash);
            EXPECT_EQ(a.bakeSeconds, b.bakeSeconds);
            EXPECT_EQ(a.probesDropped, b.probesDropped);
            EXPECT_EQ(a.probesPruned, b.probesPruned);
        }
    }

    void putU32(std::vector<uint8_t>& out, uint32_t v) { for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }
    void putU64(std::vector<uint8_t>& out, uint64_t v) { for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }
    void putF32(std::vector<uint8_t>& out, float v) {
        uint32_t bits = 0;
        std::memcpy(&bits, &v, 4);
        putU32(out, bits);
    }

}

// R60: everything version 2 adds reads back, and a page's indirect layer follows its bounce layers
TEST(BakedLightingDataTest, Version2RoundTrip) {
    const BakedLightingData data = sampleVersion2();
    EXPECT_EQ(data.layerCount(), 4) << "a mask, a bounce, an indirect and a bounce colour layer";
    EXPECT_EQ(data.indirectLayer(0), 2);
    EXPECT_EQ(data.bounceColourLayer(0), 3);
    EXPECT_TRUE(data.hasIndirect());
    const std::vector<uint8_t> bytes = encoded(data, bakedlighting::FileForm::Editor, &testZstd);
    EXPECT_EQ(bytes[4], 2u) << "the version is 2";
    BakedLightingData read;
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(bytes, read, error)) << error;
    expectSameVersion2(data, read, true);
    EXPECT_EQ(encoded(read, bakedlighting::FileForm::Editor, &testZstd), bytes);

    // a bake of probes alone is not empty
    BakedLightingData probesOnly;
    probesOnly.probes = data.probes;
    probesOnly.probeSpacing = 2.0f;
    EXPECT_FALSE(probesOnly.empty());
    ASSERT_TRUE(bakedlighting::decode(encoded(probesOnly, bakedlighting::FileForm::Editor, nullptr), read, error)) << error;
    EXPECT_EQ(read.probes.size(), 3u);

    // a probe that is not finite, or probes without a spacing, are never written
    BakedLightingData bad = data;
    bad.probes[0].sh[1].w = std::nanf("");
    EXPECT_FALSE(bakedlighting::validate(bad, error));
    bad = data;
    bad.probeSpacing = 0.0f;
    EXPECT_FALSE(bakedlighting::validate(bad, error));
}

// R60: a version 1 file (S105's) loads, with no indirect layer, probe or reflection probe and the new
// settings at their defaults
TEST(BakedLightingDataTest, Version1StillLoads) {
    std::vector<uint8_t> v1;
    putU32(v1, BakedLightingData::MAGIC);
    putU32(v1, 1);
    putU32(v1, 1);                  // the editor section follows, the payload is raw
    putF32(v1, 16.0f);              // texels per metre
    putU32(v1, 1024);
    putU32(v1, 8);
    putU32(v1, 4);
    putU32(v1, 32);
    putU32(v1, 64);
    v1.push_back(1);                // final
    putU64(v1, 1764400000);
    for (int i = 0; i < 6; i++) putU32(v1, 0);   // no page, no depth atlas
    putU32(v1, 1);                  // one light, no channel, no tile
    putU32(v1, 7);
    putF32(v1, 1.0f); putF32(v1, 2.0f); putF32(v1, 3.0f);
    putF32(v1, 5.0f);
    putF32(v1, 0.0f);
    v1.push_back(0);
    putF32(v1, 0.0f); putF32(v1, -1.0f); putF32(v1, 0.0f);
    putF32(v1, -1.0f);
    putU32(v1, 0xFFFFFFFFu); putU32(v1, 0xFFFFFFFFu); putU32(v1, 0xFFFFFFFFu);
    putF32(v1, 0.0f);
    v1.push_back(static_cast<uint8_t>(LightBakeState::BAKED));
    putU32(v1, 0);                  // no receiver
    putU64(v1, 0x99ull);            // the editor section: settings hash, no contributor, the light's statistics
    putU32(v1, 0);
    putU32(v1, 0); putF32(v1, 0.0f); putU32(v1, 0);
    putU64(v1, 0);                  // an empty payload
    putU64(v1, 0);

    BakedLightingData read = sampleVersion2();
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(v1, read, error)) << error;
    ASSERT_EQ(read.lights.size(), 1u);
    EXPECT_EQ(read.lights[0].entity, 7u);
    EXPECT_EQ(read.settings.texelsPerMeter, 16.0f);
    EXPECT_TRUE(read.settings.newSettingsAreDefault());
    EXPECT_EQ(read.indirectLayersPerPage, 0);
    EXPECT_FALSE(read.hasIndirect());
    EXPECT_TRUE(read.probes.empty());
    EXPECT_TRUE(read.reflectionProbes.empty());
    EXPECT_TRUE(read.materials.empty());
    EXPECT_EQ(read.settingsHash, 0x99ull);
}

// R61: the player form keeps the probes and reflection probes and drops the material and ambient hashes
TEST(BakedLightingDataTest, CookStripsMaterialAndAmbientHashes) {
    const BakedLightingData data = sampleVersion2();
    BakedLightingData read;
    std::string error;
    ASSERT_TRUE(bakedlighting::decode(encoded(data, bakedlighting::FileForm::Player, &testZstd), read, error)) << error;
    expectSameVersion2(data, read, false);
    EXPECT_TRUE(read.materials.empty());
    EXPECT_EQ(read.ambientHash, 0u);
    EXPECT_EQ(read.bakeSeconds, 0.0);
    EXPECT_EQ(read.probesPruned, 0u);
}

// R85 for version 2: the reflection probes and material hashes follow the remap too
TEST(BakedLightingDataTest, RemapCoversReflectionProbesAndMaterials) {
    BakedLightingData data = sampleVersion2();
    bakedlighting::remapEntities(data, {{10, 10}, {20, 20}, {30, 30}, {100, 1100}, {101, 1101}, {200, 1200}});
    ASSERT_EQ(data.reflectionProbes.size(), 1u);
    EXPECT_EQ(data.reflectionProbes[0].entity, 1200u);
    ASSERT_EQ(data.materials.size(), 2u);
    EXPECT_EQ(data.materials[0].entity, 1100u);
}

// R7, R14: the indirect texel and the SH conventions
TEST(BakedLightingDataTest, IndirectAndShConventions) {
    using namespace bakedlighting;
    EXPECT_EQ(encodeIndirect(2.0f, 2.0f), 255);
    EXPECT_EQ(encodeIndirect(0.5f, 2.0f), 128);
    EXPECT_NEAR(decodeIndirect(encodeIndirect(0.3f, 2.0f), 2.0f), 0.3f, 0.01f);
    EXPECT_EQ(encodeVisibility(1.5f), 255);
    EXPECT_EQ(encodeVisibility(0.0f), 0);
    Vector4 sh[3] = {Vector4(0.0f, 0.5f, 0.0f, 0.5f), Vector4(0.0f, 0.5f, 0.0f, 0.5f), Vector4(0.0f, 0.0f, 0.0f, 0.25f)};
    EXPECT_EQ(evaluateSh(sh, Vector3(0.0f, 1.0f, 0.0f)), Vector3(1.0f, 1.0f, 0.25f));
    EXPECT_EQ(evaluateSh(sh, Vector3(0.0f, -1.0f, 0.0f)), Vector3(0.0f, 0.0f, 0.25f));
}

}  // namespace BakedLightingDataTest_cpp
