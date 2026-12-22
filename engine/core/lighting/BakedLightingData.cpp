// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

// The .lightbake file (docs/specs/S105-baked-dynamic-lighting.md §6.3, R24, R83-R86): explicit
// little-endian bytes, never a struct dump, so every target reads the same file. A reader trusts
// nothing: every count is bounded by the bytes left, every index by what it indexes, and the
// payload's size by the atlas the header describes, before anything is allocated or decoded.

#include "lighting/BakedLightingData.h"

#include "io/AtomicFile.h"
#include "io/Data.h"
#include "io/ResourcePack.h"

#include "zstd.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

using namespace jasperengine;

namespace jasperengine::bakedlighting {
namespace {

    constexpr uint32_t LIGHTBAKE_FLAG_EDITOR = 1u;
    constexpr uint32_t LIGHTBAKE_FLAG_ZSTD = 2u;
    constexpr int LIGHTBAKE_MAX_PAGE_SIZE = 4096;
    constexpr int LIGHTBAKE_MAX_MASK_LAYERS = bakedlighting::MAX_MASK_CHANNELS / 4;
    constexpr int LIGHTBAKE_MAX_BOUNCE_LAYERS = bakedlighting::MAX_BOUNCE_CHANNELS / 4;
    // the smallest records, which bound a count by the bytes left before anything is allocated
    constexpr size_t LIGHTBAKE_LIGHT_BYTES = 4 + 12 + 4 + 4 + 1 + 12 + 4 + 4 + 4 + 4 + 4 + 1;
    constexpr size_t LIGHTBAKE_RECEIVER_BYTES = 4 + 4 + 64 + 16 + 4;
    constexpr size_t LIGHTBAKE_RECEIVER_LIGHT_BYTES = 4 + 1;
    constexpr size_t LIGHTBAKE_CONTRIBUTOR_BYTES = 4 + 8;
    constexpr size_t LIGHTBAKE_PROBE_BYTES = 12 + 48 + 4 + 1;
    constexpr size_t LIGHTBAKE_REFLECTION_BYTES = 4 + 12 + 8 + 4 + 4;
    constexpr uint32_t LIGHTBAKE_MAX_PATH = 4096;

    class LightBakeWriter {
    public:
        explicit LightBakeWriter(std::vector<uint8_t>& out): out(out) {}
        void u8(uint8_t v) { out.push_back(v); }
        void u32(uint32_t v) { for (int i = 0; i < 4; i++) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }
        void u64(uint64_t v) { for (int i = 0; i < 8; i++) out.push_back(static_cast<uint8_t>(v >> (8 * i))); }
        void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
        void i64(int64_t v) { u64(static_cast<uint64_t>(v)); }
        void f32(float v) {
            uint32_t bits = 0;
            std::memcpy(&bits, &v, 4);
            u32(bits);
        }
        void vec3(const Vector3& v) { f32(v.x); f32(v.y); f32(v.z); }
        void vec4(const Vector4& v) { f32(v.x); f32(v.y); f32(v.z); f32(v.w); }
        void f64(double v) {
            uint64_t bits = 0;
            std::memcpy(&bits, &v, 8);
            u64(bits);
        }
        void text(const std::string& v) {
            u32(static_cast<uint32_t>(v.size()));
            bytes(reinterpret_cast<const uint8_t*>(v.data()), v.size());
        }
        void bytes(const uint8_t* data, size_t size) { out.insert(out.end(), data, data + size); }
    private:
        std::vector<uint8_t>& out;
    };

    // Every read past the end returns 0 and sets failed: the caller checks once per record
    class LightBakeReader {
    public:
        explicit LightBakeReader(std::span<const uint8_t> bytes): data(bytes) {}
        bool failed = false;
        size_t left() const { return failed ? 0 : data.size() - at; }
        bool atEnd() const { return !failed && at == data.size(); }
        bool take(size_t size) {
            if (failed || data.size() - at < size) {
                failed = true;
                return false;
            }
            return true;
        }
        uint8_t u8() { if (!take(1)) return 0; return data[at++]; }
        uint32_t u32() {
            if (!take(4)) return 0;
            uint32_t v = 0;
            for (int i = 0; i < 4; i++) v |= static_cast<uint32_t>(data[at++]) << (8 * i);
            return v;
        }
        uint64_t u64() {
            if (!take(8)) return 0;
            uint64_t v = 0;
            for (int i = 0; i < 8; i++) v |= static_cast<uint64_t>(data[at++]) << (8 * i);
            return v;
        }
        int32_t i32() { return static_cast<int32_t>(u32()); }
        int64_t i64() { return static_cast<int64_t>(u64()); }
        float f32() {
            const uint32_t bits = u32();
            float v = 0.0f;
            std::memcpy(&v, &bits, 4);
            return v;
        }
        Vector3 vec3() {
            const float x = f32();
            const float y = f32();
            const float z = f32();
            return Vector3(x, y, z);
        }
        Vector4 vec4() {
            const float x = f32();
            const float y = f32();
            const float z = f32();
            const float w = f32();
            return Vector4(x, y, z, w);
        }
        double f64() {
            const uint64_t bits = u64();
            double v = 0.0;
            std::memcpy(&v, &bits, 8);
            return v;
        }
        // a string of at most `limit` bytes; failed past it
        std::string text(uint32_t limit) {
            const uint32_t size = u32();
            if (failed || size > limit || !take(size)) {
                failed = true;
                return std::string();
            }
            std::string v(reinterpret_cast<const char*>(data.data() + at), size);
            at += size;
            return v;
        }
        std::span<const uint8_t> span(size_t size) {
            if (!take(size)) return {};
            const std::span<const uint8_t> out = data.subspan(at, size);
            at += size;
            return out;
        }
    private:
        std::span<const uint8_t> data;
        size_t at = 0;
    };

    bool isLightBakePowerOfTwo(int value) { return value > 0 && (value & (value - 1)) == 0; }

    bool refuseLightBake(std::string& error, const std::string& why) {
        error = why;
        return false;
    }

    uint64_t lightBakeLayerBytes(const BakedLightingData& data) {
        return static_cast<uint64_t>(data.layerCount()) * static_cast<uint64_t>(data.pageSize) * static_cast<uint64_t>(data.pageSize) * 4u;
    }

    uint64_t lightBakeDepthTexels(const BakedLightingData& data) {
        return static_cast<uint64_t>(data.depthAtlasSize) * static_cast<uint64_t>(data.depthAtlasSize);
    }

    // The atlas's numbers alone (what bounds the payload, checked before the payload is read)
    bool validateLightBakeAtlas(const BakedLightingData& data, std::string& error) {
        if (data.pageCount < 0 || data.pageCount > bakedlighting::MAX_PAGES)
            return refuseLightBake(error, "page count " + std::to_string(data.pageCount) + " is outside 0.." + std::to_string(bakedlighting::MAX_PAGES));
        if (data.pageCount > 0 && (!isLightBakePowerOfTwo(data.pageSize) || data.pageSize > LIGHTBAKE_MAX_PAGE_SIZE))
            return refuseLightBake(error, "page size " + std::to_string(data.pageSize) + " is not a power of two up to " + std::to_string(LIGHTBAKE_MAX_PAGE_SIZE));
        if (data.pageCount == 0 && data.pageSize != 0) return refuseLightBake(error, "a page size without pages");
        if (data.maskLayersPerPage < 0 || data.maskLayersPerPage > LIGHTBAKE_MAX_MASK_LAYERS)
            return refuseLightBake(error, "mask layers per page " + std::to_string(data.maskLayersPerPage) + " is outside 0.." + std::to_string(LIGHTBAKE_MAX_MASK_LAYERS));
        if (data.bounceLayersPerPage < 0 || data.bounceLayersPerPage > LIGHTBAKE_MAX_BOUNCE_LAYERS)
            return refuseLightBake(error, "bounce layers per page " + std::to_string(data.bounceLayersPerPage) + " is outside 0.." + std::to_string(LIGHTBAKE_MAX_BOUNCE_LAYERS));
        if (data.indirectLayersPerPage < 0 || data.indirectLayersPerPage > 1)
            return refuseLightBake(error, "indirect layers per page " + std::to_string(data.indirectLayersPerPage) + " is outside 0..1");
        if (data.bounceColourLayersPerPage < 0 || data.bounceColourLayersPerPage > 1 || (data.bounceColourLayersPerPage > 0 && data.bounceLayersPerPage == 0))
            return refuseLightBake(error, "bounce colour layers per page " + std::to_string(data.bounceColourLayersPerPage) + " is outside 0..1 or without bounce layers");
        if (!std::isfinite(data.indirectScale) || data.indirectScale < 0.0f)
            return refuseLightBake(error, "the indirect scale is not a finite number of 0 or more");
        if (static_cast<uint8_t>(data.settings.lightProbes) > static_cast<uint8_t>(LightProbeBakeMode::AUTO))
            return refuseLightBake(error, "unknown light probe mode " + std::to_string(static_cast<int>(data.settings.lightProbes)));
        if (data.depthAtlasSize < 0 || data.depthAtlasSize > bakedlighting::MAX_DEPTH_ATLAS_SIZE)
            return refuseLightBake(error, "depth atlas size " + std::to_string(data.depthAtlasSize) + " is outside 0.." + std::to_string(bakedlighting::MAX_DEPTH_ATLAS_SIZE));
        if (data.depthAtlasSize > 0 && (data.depthTileSize <= 0 || data.depthTileSize + 2 > data.depthAtlasSize))
            return refuseLightBake(error, "depth tile size " + std::to_string(data.depthTileSize) + " does not fit the depth atlas");
        if (data.depthAtlasSize == 0 && data.depthTileSize != 0) return refuseLightBake(error, "a depth tile size without a depth atlas");
        if (data.quality != LightBakeQuality::PREVIEW && data.quality != LightBakeQuality::FINAL)
            return refuseLightBake(error, "unknown quality " + std::to_string(static_cast<int>(data.quality)));
        return true;
    }

    // What indexes into the atlas and the light table (checked once the payload is known to fit)
    bool validateLightBakeEntries(const BakedLightingData& data, std::string& error) {
        // no page, no channel: a bake without receivers keeps only its lights' depth tiles
        const int maskChannels = data.pageCount > 0 ? data.maskLayersPerPage * 4 : 0;
        const int bounceChannels = data.pageCount > 0 ? data.bounceLayersPerPage * 4 : 0;
        const int tilesPerRow = data.depthTilesPerRow();
        const int tiles = tilesPerRow * tilesPerRow;
        for (size_t i = 0; i < data.lights.size(); i++) {
            const BakedLight& light = data.lights[i];
            const std::string what = "light " + std::to_string(i) + " (entity " + std::to_string(light.entity) + ")";
            if (light.maskChannel < -1 || light.maskChannel >= maskChannels) return refuseLightBake(error, what + " has mask channel " + std::to_string(light.maskChannel) + " of " + std::to_string(maskChannels));
            if (light.bounceChannel < -1 || light.bounceChannel >= bounceChannels) return refuseLightBake(error, what + " has bounce channel " + std::to_string(light.bounceChannel) + " of " + std::to_string(bounceChannels));
            if (light.depthTile < -1 || light.depthTile >= tiles) return refuseLightBake(error, what + " has depth tile " + std::to_string(light.depthTile) + " of " + std::to_string(tiles));
            if (light.state != LightBakeState::BAKED && light.state != LightBakeState::OVERFLOWED)
                return refuseLightBake(error, what + " has state " + std::to_string(static_cast<int>(light.state)) + " (a bake stores BAKED or OVERFLOWED)");
        }
        for (size_t i = 0; i < data.receivers.size(); i++) {
            const BakedReceiver& receiver = data.receivers[i];
            const std::string what = "receiver " + std::to_string(i) + " (entity " + std::to_string(receiver.entity) + ")";
            if (receiver.page < 0 || receiver.page >= data.pageCount) return refuseLightBake(error, what + " is on page " + std::to_string(receiver.page) + " of " + std::to_string(data.pageCount));
            const int64_t block = static_cast<int64_t>(receiver.size) + 2 * bakedlighting::RECEIVER_PADDING;
            if (receiver.size < 1 || receiver.x < 0 || receiver.y < 0 || receiver.x + block > data.pageSize || receiver.y + block > data.pageSize)
                return refuseLightBake(error, what + " does not fit its page");
            for (const BakedReceiverLight& entry : receiver.lights) {
                if (entry.light >= data.lights.size()) return refuseLightBake(error, what + " names light " + std::to_string(entry.light) + " of " + std::to_string(data.lights.size()));
            }
        }
        for (size_t i = 0; i < data.probes.size(); i++) {
            const BakedLightProbe& probe = data.probes[i];
            bool finite = std::isfinite(probe.position.x) && std::isfinite(probe.position.y) && std::isfinite(probe.position.z) &&
                          std::isfinite(probe.skyVisibility);
            for (const Vector4& sh : probe.sh) finite = finite && std::isfinite(sh.x) && std::isfinite(sh.y) && std::isfinite(sh.z) && std::isfinite(sh.w);
            if (!finite) return refuseLightBake(error, "light probe " + std::to_string(i) + " holds a number that is not finite");
        }
        if (!std::isfinite(data.probeSpacing) || data.probeSpacing < 0.0f || (!data.probes.empty() && data.probeSpacing <= 0.0f))
            return refuseLightBake(error, "the light probes have no spacing");
        for (const BakedReflectionProbe& probe : data.reflectionProbes) {
            if (probe.texture.size() > LIGHTBAKE_MAX_PATH) return refuseLightBake(error, "a reflection probe's texture path is too long");
            if (probe.resolution < 0) return refuseLightBake(error, "a reflection probe has a negative resolution");
        }
        if (data.layers.size() != lightBakeLayerBytes(data))
            return refuseLightBake(error, "the layers hold " + std::to_string(data.layers.size()) + " bytes, the atlas needs " + std::to_string(lightBakeLayerBytes(data)));
        if (data.depth.size() != lightBakeDepthTexels(data))
            return refuseLightBake(error, "the depth atlas holds " + std::to_string(data.depth.size()) + " texels, its size needs " + std::to_string(lightBakeDepthTexels(data)));
        return true;
    }

    void writeBakedLight(LightBakeWriter& w, const BakedLight& light) {
        w.u32(light.entity);
        w.vec3(light.position);
        w.f32(light.range);
        w.f32(light.sourceRadius);
        w.u8(static_cast<uint8_t>((light.softShadows ? 1u : 0u) | (light.bounce ? 2u : 0u) | (light.spot ? 4u : 0u)));
        w.vec3(light.direction);
        w.f32(light.outerConeCos);
        w.i32(light.maskChannel);
        w.i32(light.bounceChannel);
        w.i32(light.depthTile);
        w.f32(light.bounceScale);
        w.u8(static_cast<uint8_t>(light.state));
    }

    void readBakedLight(LightBakeReader& r, BakedLight& light) {
        light.entity = r.u32();
        light.position = r.vec3();
        light.range = r.f32();
        light.sourceRadius = r.f32();
        const uint8_t bits = r.u8();
        light.softShadows = (bits & 1u) != 0;
        light.bounce = (bits & 2u) != 0;
        light.spot = (bits & 4u) != 0;
        light.direction = r.vec3();
        light.outerConeCos = r.f32();
        light.maskChannel = r.i32();
        light.bounceChannel = r.i32();
        light.depthTile = r.i32();
        light.bounceScale = r.f32();
        light.state = static_cast<LightBakeState>(r.u8());
    }

    // The receivers' lists after a light table change: entries of removed lights go, the rest
    // follow their light's new index (`newIndex[old]`, -1 removed)
    void reindexBakedReceivers(BakedLightingData& data, const std::vector<int64_t>& newIndex) {
        for (BakedReceiver& receiver : data.receivers) {
            std::vector<BakedReceiverLight> kept;
            kept.reserve(receiver.lights.size());
            for (const BakedReceiverLight& entry : receiver.lights) {
                if (entry.light < newIndex.size() && newIndex[entry.light] >= 0) {
                    kept.push_back({static_cast<uint32_t>(newIndex[entry.light]), entry.meanCoverage});
                }
            }
            receiver.lights = std::move(kept);
        }
    }

    // Keeps the lights `keep` says, in order, and re-indexes the receivers; returns the removed
    template<typename Keep>
    std::vector<Entity> filterBakedLights(BakedLightingData& data, Keep keep) {
        std::vector<Entity> removed;
        std::vector<int64_t> newIndex(data.lights.size(), -1);
        std::vector<BakedLight> kept;
        kept.reserve(data.lights.size());
        for (size_t i = 0; i < data.lights.size(); i++) {
            if (keep(data.lights[i])) {
                newIndex[i] = static_cast<int64_t>(kept.size());
                kept.push_back(data.lights[i]);
            } else {
                removed.push_back(data.lights[i].entity);
            }
        }
        if (removed.empty()) return removed;
        data.lights = std::move(kept);
        reindexBakedReceivers(data, newIndex);
        return removed;
    }

    template<size_t N>
    int snapBakeSetting(int value, const int (&allowed)[N]) {
        int best = allowed[0];
        for (int candidate : allowed) {
            const int64_t distance = std::abs(static_cast<int64_t>(candidate) - value);
            if (distance < std::abs(static_cast<int64_t>(best) - value)) best = candidate;
        }
        return best;
    }

    template<size_t N>
    bool isBakeSettingIn(double value, const int (&allowed)[N]) {
        for (int candidate : allowed) if (value == static_cast<double>(candidate)) return true;
        return false;
    }

    constexpr int BAKE_ATLAS_SIZES[] = {512, 1024, 2048, 4096};
    constexpr int BAKE_MASK_CHANNEL_COUNTS[] = {4, 8, 12, 16};
    constexpr int BAKE_BOUNCE_CHANNEL_COUNTS[] = {0, 4, 8};
    constexpr int BAKE_DEPTH_TILE_SIZES[] = {32, 64, 128};
    constexpr int BAKE_MIN_BOUNCE_SAMPLES = 16;
    constexpr int BAKE_MAX_BOUNCE_SAMPLES = 256;

}
}

bool bakedlighting::validate(const BakedLightingData& data, std::string& error) {
    return validateLightBakeAtlas(data, error) && validateLightBakeEntries(data, error);
}

bool bakedlighting::encode(const BakedLightingData& data, FileForm form, PayloadCompressor compress, std::vector<uint8_t>& out, std::string& error) {
    if (!validate(data, error)) return false;
    const bool editor = form == FileForm::Editor;

    std::vector<uint8_t> bytes;
    LightBakeWriter w(bytes);
    w.u32(BakedLightingData::MAGIC);
    w.u32(BakedLightingData::VERSION);
    w.u32((editor ? LIGHTBAKE_FLAG_EDITOR : 0u) | (compress ? LIGHTBAKE_FLAG_ZSTD : 0u));

    const BakedLightingSettings& settings = data.settings;
    w.f32(settings.texelsPerMeter);
    w.i32(settings.maxAtlasSize);
    w.i32(settings.maskChannels);
    w.i32(settings.bounceChannels);
    w.i32(settings.bounceSamples);
    w.i32(settings.depthTileSize);
    w.u8(static_cast<uint8_t>(data.quality));
    w.i64(data.bakedAt);

    w.i32(data.pageSize);
    w.i32(data.pageCount);
    w.i32(data.maskLayersPerPage);
    w.i32(data.bounceLayersPerPage);
    w.i32(data.depthAtlasSize);
    w.i32(data.depthTileSize);

    // version 2: the settings of docs/specs/baked-probes-and-indirect.md and the indirect layers
    w.u8(settings.indirect ? 1u : 0u);
    w.i32(settings.indirectBounces);
    w.i32(settings.skySamples);
    w.f32(settings.indirectResolution);
    w.u8(static_cast<uint8_t>(settings.lightProbes));
    w.f32(settings.probeSpacing);
    w.i32(settings.maxProbes);
    w.i32(settings.reflectionBounces);
    w.i32(data.indirectLayersPerPage);
    w.f32(data.indirectScale);
    w.i32(data.bounceColourLayersPerPage);

    w.u32(static_cast<uint32_t>(data.lights.size()));
    for (const BakedLight& light : data.lights) writeBakedLight(w, light);

    w.u32(static_cast<uint32_t>(data.receivers.size()));
    for (const BakedReceiver& receiver : data.receivers) {
        w.u32(receiver.entity);
        w.u32(receiver.submesh);
        for (float value : receiver.worldTransform) w.f32(value);
        w.i32(receiver.page);
        w.i32(receiver.x);
        w.i32(receiver.y);
        w.i32(receiver.size);
        w.u32(static_cast<uint32_t>(receiver.lights.size()));
        for (const BakedReceiverLight& entry : receiver.lights) {
            w.u32(entry.light);
            w.u8(entry.meanCoverage);
        }
    }

    // version 2: the probes and the reflection probes
    w.u32(static_cast<uint32_t>(data.probes.size()));
    for (const BakedLightProbe& probe : data.probes) {
        w.vec3(probe.position);
        for (const Vector4& sh : probe.sh) w.vec4(sh);
        w.f32(probe.skyVisibility);
        w.u8(probe.group ? 1u : 0u);
    }
    w.f32(data.probeSpacing);
    w.u32(static_cast<uint32_t>(data.reflectionProbes.size()));
    for (const BakedReflectionProbe& probe : data.reflectionProbes) {
        w.u32(probe.entity);
        w.vec3(probe.position);
        w.u64(probe.inputsHash);
        w.i32(probe.resolution);
        w.text(probe.texture);
    }
    w.u64(data.captureHash);

    if (editor) {
        w.u64(data.settingsHash);
        w.u32(static_cast<uint32_t>(data.contributors.size()));
        for (const BakedContributorHash& contributor : data.contributors) {
            w.u32(contributor.entity);
            w.u64(contributor.hash);
        }
        for (const BakedLight& light : data.lights) {
            w.u32(light.texels);
            w.f32(light.meanCoverage);
            w.u32(light.receivers);
        }
        // version 2
        w.u32(static_cast<uint32_t>(data.materials.size()));
        for (const BakedContributorHash& material : data.materials) {
            w.u32(material.entity);
            w.u64(material.hash);
        }
        w.u64(data.ambientHash);
        w.f64(data.bakeSeconds);
        w.u32(data.probesDropped);
        w.u32(data.probesPruned);
    }

    std::vector<uint8_t> raw;
    raw.reserve(data.layers.size() + data.depth.size() * 2);
    raw.insert(raw.end(), data.layers.begin(), data.layers.end());
    for (uint16_t half : data.depth) {
        raw.push_back(static_cast<uint8_t>(half));
        raw.push_back(static_cast<uint8_t>(half >> 8));
    }
    w.u64(raw.size());
    if (compress) {
        std::vector<uint8_t> packed;
        if (!compress(std::span<const uint8_t>(raw), packed)) return refuseLightBake(error, "the payload could not be compressed");
        w.u64(packed.size());
        w.bytes(packed.data(), packed.size());
    } else {
        w.u64(raw.size());
        w.bytes(raw.data(), raw.size());
    }
    out = std::move(bytes);
    return true;
}

bool bakedlighting::decode(std::span<const uint8_t> bytes, BakedLightingData& out, std::string& error) {
    LightBakeReader r(bytes);
    if (r.u32() != BakedLightingData::MAGIC || r.failed) return refuseLightBake(error, "not a .lightbake file (bad magic)");
    const uint32_t version = r.u32();
    if (r.failed) return refuseLightBake(error, "the file is truncated");
    if (version > BakedLightingData::VERSION) {
        return refuseLightBake(error, "the .lightbake is version " + std::to_string(version) + ", newer than version " +
                    std::to_string(BakedLightingData::VERSION) + " this build reads: bake the scene again, or open it in a newer editor");
    }
    if (version == 0) return refuseLightBake(error, "the .lightbake has version 0 (corrupt)");
    const uint32_t flags = r.u32();
    if ((flags & ~(LIGHTBAKE_FLAG_EDITOR | LIGHTBAKE_FLAG_ZSTD)) != 0) return refuseLightBake(error, "unknown flags " + std::to_string(flags));

    BakedLightingData data;
    data.settings.texelsPerMeter = r.f32();
    data.settings.maxAtlasSize = r.i32();
    data.settings.maskChannels = r.i32();
    data.settings.bounceChannels = r.i32();
    data.settings.bounceSamples = r.i32();
    data.settings.depthTileSize = r.i32();
    data.quality = static_cast<LightBakeQuality>(r.u8());
    data.bakedAt = r.i64();

    data.pageSize = r.i32();
    data.pageCount = r.i32();
    data.maskLayersPerPage = r.i32();
    data.bounceLayersPerPage = r.i32();
    data.depthAtlasSize = r.i32();
    data.depthTileSize = r.i32();
    // a version 1 file has none of docs/specs/baked-probes-and-indirect.md: its settings stay at their defaults
    if (version >= 2) {
        data.settings.indirect = r.u8() != 0;
        data.settings.indirectBounces = r.i32();
        data.settings.skySamples = r.i32();
        data.settings.indirectResolution = r.f32();
        data.settings.lightProbes = static_cast<LightProbeBakeMode>(r.u8());
        data.settings.probeSpacing = r.f32();
        data.settings.maxProbes = r.i32();
        data.settings.reflectionBounces = r.i32();
        data.indirectLayersPerPage = r.i32();
        data.indirectScale = r.f32();
        data.bounceColourLayersPerPage = r.i32();
    }
    if (r.failed) return refuseLightBake(error, "the file is truncated");
    if (!validateLightBakeAtlas(data, error)) return false;

    const uint32_t lightCount = r.u32();
    if (r.failed || lightCount > r.left() / LIGHTBAKE_LIGHT_BYTES) return refuseLightBake(error, "the file is truncated (lights)");
    data.lights.resize(lightCount);
    for (BakedLight& light : data.lights) readBakedLight(r, light);

    const uint32_t receiverCount = r.u32();
    if (r.failed || receiverCount > r.left() / LIGHTBAKE_RECEIVER_BYTES) return refuseLightBake(error, "the file is truncated (receivers)");
    data.receivers.resize(receiverCount);
    for (BakedReceiver& receiver : data.receivers) {
        receiver.entity = r.u32();
        receiver.submesh = r.u32();
        for (float& value : receiver.worldTransform) value = r.f32();
        receiver.page = r.i32();
        receiver.x = r.i32();
        receiver.y = r.i32();
        receiver.size = r.i32();
        const uint32_t count = r.u32();
        if (r.failed || count > r.left() / LIGHTBAKE_RECEIVER_LIGHT_BYTES) return refuseLightBake(error, "the file is truncated (a receiver's lights)");
        receiver.lights.resize(count);
        for (BakedReceiverLight& entry : receiver.lights) {
            entry.light = r.u32();
            entry.meanCoverage = r.u8();
        }
    }

    if (version >= 2) {
        const uint32_t probeCount = r.u32();
        if (r.failed || probeCount > r.left() / LIGHTBAKE_PROBE_BYTES) return refuseLightBake(error, "the file is truncated (light probes)");
        data.probes.resize(probeCount);
        for (BakedLightProbe& probe : data.probes) {
            probe.position = r.vec3();
            for (Vector4& sh : probe.sh) sh = r.vec4();
            probe.skyVisibility = r.f32();
            probe.group = r.u8() != 0;
        }
        data.probeSpacing = r.f32();
        const uint32_t reflectionCount = r.u32();
        if (r.failed || reflectionCount > r.left() / LIGHTBAKE_REFLECTION_BYTES) return refuseLightBake(error, "the file is truncated (reflection probes)");
        data.reflectionProbes.resize(reflectionCount);
        for (BakedReflectionProbe& probe : data.reflectionProbes) {
            probe.entity = r.u32();
            probe.position = r.vec3();
            probe.inputsHash = r.u64();
            probe.resolution = r.i32();
            probe.texture = r.text(LIGHTBAKE_MAX_PATH);
            if (r.failed) return refuseLightBake(error, "the file is truncated (a reflection probe)");
        }
        data.captureHash = r.u64();
        if (r.failed) return refuseLightBake(error, "the file is truncated");
    }

    if (flags & LIGHTBAKE_FLAG_EDITOR) {
        data.settingsHash = r.u64();
        const uint32_t contributorCount = r.u32();
        if (r.failed || contributorCount > r.left() / LIGHTBAKE_CONTRIBUTOR_BYTES) return refuseLightBake(error, "the file is truncated (contributors)");
        data.contributors.resize(contributorCount);
        for (BakedContributorHash& contributor : data.contributors) {
            contributor.entity = r.u32();
            contributor.hash = r.u64();
        }
        for (BakedLight& light : data.lights) {
            light.texels = r.u32();
            light.meanCoverage = r.f32();
            light.receivers = r.u32();
        }
        if (version >= 2) {
            const uint32_t materialCount = r.u32();
            if (r.failed || materialCount > r.left() / LIGHTBAKE_CONTRIBUTOR_BYTES) return refuseLightBake(error, "the file is truncated (materials)");
            data.materials.resize(materialCount);
            for (BakedContributorHash& material : data.materials) {
                material.entity = r.u32();
                material.hash = r.u64();
            }
            data.ambientHash = r.u64();
            data.bakeSeconds = r.f64();
            data.probesDropped = r.u32();
            data.probesPruned = r.u32();
        }
    }

    const uint64_t rawSize = r.u64();
    const uint64_t storedSize = r.u64();
    if (r.failed) return refuseLightBake(error, "the file is truncated (payload)");
    const uint64_t expected = lightBakeLayerBytes(data) + lightBakeDepthTexels(data) * 2u;
    if (rawSize != expected)
        return refuseLightBake(error, "the payload holds " + std::to_string(rawSize) + " bytes, the atlas needs " + std::to_string(expected));
    if (storedSize > r.left()) return refuseLightBake(error, "the file is truncated (payload)");
    const std::span<const uint8_t> stored = r.span(static_cast<size_t>(storedSize));
    if (!r.atEnd()) return refuseLightBake(error, "unexpected bytes after the payload");

    std::vector<uint8_t> unpacked;
    std::span<const uint8_t> raw = stored;
    if (flags & LIGHTBAKE_FLAG_ZSTD) {
        const unsigned long long frame = ZSTD_getFrameContentSize(stored.data(), stored.size());
        if (frame == ZSTD_CONTENTSIZE_ERROR || frame == ZSTD_CONTENTSIZE_UNKNOWN || frame != rawSize)
            return refuseLightBake(error, "the payload is corrupt (its zstd frame does not hold the atlas)");
        unpacked.resize(static_cast<size_t>(rawSize));
        const size_t produced = ZSTD_decompress(unpacked.data(), unpacked.size(), stored.data(), stored.size());
        if (ZSTD_isError(produced) || produced != rawSize) return refuseLightBake(error, "the payload is corrupt (zstd)");
        raw = std::span<const uint8_t>(unpacked);
    } else if (storedSize != rawSize) {
        return refuseLightBake(error, "the payload holds " + std::to_string(storedSize) + " bytes, the atlas needs " + std::to_string(rawSize));
    }
    const size_t layerSize = static_cast<size_t>(lightBakeLayerBytes(data));
    data.layers.assign(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(layerSize));
    data.depth.resize(static_cast<size_t>(lightBakeDepthTexels(data)));
    for (size_t i = 0; i < data.depth.size(); i++) {
        data.depth[i] = static_cast<uint16_t>(raw[layerSize + 2 * i] | (raw[layerSize + 2 * i + 1] << 8));
    }
    if (!validateLightBakeEntries(data, error)) return false;
    out = std::move(data);
    return true;
}

bool bakedlighting::writeFile(const std::filesystem::path& file, const BakedLightingData& data, FileForm form, PayloadCompressor compress, std::string& error) {
    std::vector<uint8_t> bytes;
    if (!encode(data, form, compress, bytes, error)) return false;
    io::AtomicWriteOptions options;
    options.skipIfUnchanged = true;     // a rebake with the same result keeps the file's time (and its VCS state)
    const io::WriteResult written = io::writeFileAtomic(file, std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()), options);
    if (!written.ok()) return refuseLightBake(error, io::describeWriteError(written));
    return true;
}

bool bakedlighting::loadFile(const std::string& path, BakedLightingData& out, std::string& error) {
    std::span<const uint8_t> inPlace;
    if (ResourcePack::view(path, inPlace)) {
        if (decode(inPlace, out, error)) return true;
        error = "'" + path + "': " + error;
        return false;
    }
    Data file;
    if (file.open(path.c_str()) != FileErrors::FILEDATA_OK) return refuseLightBake(error, "cannot read '" + path + "'");
    const std::span<const uint8_t> bytes(file.getMemPtr(), file.length());
    if (decode(bytes, out, error)) return true;
    error = "'" + path + "': " + error;
    return false;
}

std::vector<Entity> bakedlighting::dropLights(BakedLightingData& data, const std::set<Entity>& lights) {
    if (lights.empty()) return {};
    return filterBakedLights(data, [&](const BakedLight& light) { return lights.count(light.entity) == 0; });
}

void bakedlighting::remapEntities(BakedLightingData& data, const std::unordered_map<Entity, Entity>& map) {
    filterBakedLights(data, [&](const BakedLight& light) { return map.count(light.entity) > 0; });
    for (BakedLight& light : data.lights) light.entity = map.at(light.entity);
    data.receivers.erase(std::remove_if(data.receivers.begin(), data.receivers.end(),
                                        [&](const BakedReceiver& receiver) { return map.count(receiver.entity) == 0; }),
                         data.receivers.end());
    for (BakedReceiver& receiver : data.receivers) receiver.entity = map.at(receiver.entity);
    data.contributors.erase(std::remove_if(data.contributors.begin(), data.contributors.end(),
                                           [&](const BakedContributorHash& contributor) { return map.count(contributor.entity) == 0; }),
                            data.contributors.end());
    for (BakedContributorHash& contributor : data.contributors) contributor.entity = map.at(contributor.entity);
    data.materials.erase(std::remove_if(data.materials.begin(), data.materials.end(),
                                        [&](const BakedContributorHash& material) { return map.count(material.entity) == 0; }),
                         data.materials.end());
    for (BakedContributorHash& material : data.materials) material.entity = map.at(material.entity);
    data.reflectionProbes.erase(std::remove_if(data.reflectionProbes.begin(), data.reflectionProbes.end(),
                                               [&](const BakedReflectionProbe& probe) { return map.count(probe.entity) == 0; }),
                                data.reflectionProbes.end());
    for (BakedReflectionProbe& probe : data.reflectionProbes) probe.entity = map.at(probe.entity);
}

float bakedlighting::snapTexelsPerMeter(float value) {
    if (!std::isfinite(value)) return BakedLightingSettings().texelsPerMeter;
    return std::clamp(value, MIN_TEXELS_PER_METER, MAX_TEXELS_PER_METER);
}

int bakedlighting::snapMaxAtlasSize(int value) { return snapBakeSetting(value, BAKE_ATLAS_SIZES); }
int bakedlighting::snapMaskChannels(int value) { return snapBakeSetting(value, BAKE_MASK_CHANNEL_COUNTS); }
int bakedlighting::snapBounceChannels(int value) { return snapBakeSetting(value, BAKE_BOUNCE_CHANNEL_COUNTS); }
int bakedlighting::snapBounceSamples(int value) { return std::clamp(value, BAKE_MIN_BOUNCE_SAMPLES, BAKE_MAX_BOUNCE_SAMPLES); }
int bakedlighting::snapDepthTileSize(int value) { return snapBakeSetting(value, BAKE_DEPTH_TILE_SIZES); }
int bakedlighting::snapIndirectBounces(int value) { return std::clamp(value, 0, MAX_INDIRECT_BOUNCES); }
int bakedlighting::snapSkySamples(int value) { return std::clamp(value, MIN_SKY_SAMPLES, MAX_SKY_SAMPLES); }
float bakedlighting::snapIndirectResolution(float value) {
    if (!std::isfinite(value)) return BakedLightingSettings().indirectResolution;
    return std::clamp(value, MIN_INDIRECT_RESOLUTION, MAX_INDIRECT_RESOLUTION);
}
float bakedlighting::snapProbeSpacing(float value) {
    if (!std::isfinite(value)) return BakedLightingSettings().probeSpacing;
    return std::clamp(value, MIN_PROBE_SPACING, MAX_PROBE_SPACING);
}
int bakedlighting::snapMaxProbes(int value) { return std::clamp(value, MIN_MAX_PROBES, MAX_MAX_PROBES); }
int bakedlighting::snapReflectionBounces(int value) { return std::clamp(value, MIN_REFLECTION_BOUNCES, MAX_REFLECTION_BOUNCES); }

const char* bakedlighting::lightProbeBakeModeName(LightProbeBakeMode mode) {
    switch (mode) {
        case LightProbeBakeMode::OFF: return "off";
        case LightProbeBakeMode::GROUPS: return "groups";
        case LightProbeBakeMode::AUTO: return "auto";
    }
    return "off";
}

bool bakedlighting::lightProbeBakeModeFromName(std::string_view name, LightProbeBakeMode& mode) {
    for (LightProbeBakeMode candidate : {LightProbeBakeMode::OFF, LightProbeBakeMode::GROUPS, LightProbeBakeMode::AUTO}) {
        if (name == lightProbeBakeModeName(candidate)) {
            mode = candidate;
            return true;
        }
    }
    return false;
}


std::string bakedlighting::settingProblem(std::string_view name, double value) {
    if (name.substr(0, 5) == "bake_") name.remove_prefix(5);
    const bool integer = std::isfinite(value) && value == std::floor(value);
    if (name == "texels_per_meter")
        return std::isfinite(value) && value >= MIN_TEXELS_PER_METER && value <= MAX_TEXELS_PER_METER ? std::string() : "1 to 256";
    if (name == "max_atlas_size") return isBakeSettingIn(value, BAKE_ATLAS_SIZES) ? std::string() : "512, 1024, 2048 or 4096";
    if (name == "mask_channels") return isBakeSettingIn(value, BAKE_MASK_CHANNEL_COUNTS) ? std::string() : "4, 8, 12 or 16";
    if (name == "bounce_channels") return isBakeSettingIn(value, BAKE_BOUNCE_CHANNEL_COUNTS) ? std::string() : "0, 4 or 8";
    if (name == "bounce_samples")
        return integer && value >= BAKE_MIN_BOUNCE_SAMPLES && value <= BAKE_MAX_BOUNCE_SAMPLES ? std::string() : "an integer from 16 to 256";
    if (name == "depth_tile_size") return isBakeSettingIn(value, BAKE_DEPTH_TILE_SIZES) ? std::string() : "32, 64 or 128";
    // docs/specs/baked-probes-and-indirect.md R1, R10, R23 (light_probes is a name: the caller checks it)
    if (name == "indirect") return value == 0.0 || value == 1.0 ? std::string() : "true or false";
    if (name == "light_probes") return integer && value >= 0 && value <= 2 ? std::string() : "off, groups or auto";
    if (name == "indirect_bounces")
        return integer && value >= 0 && value <= MAX_INDIRECT_BOUNCES ? std::string() : "an integer from 0 to 4";
    if (name == "sky_samples")
        return integer && value >= MIN_SKY_SAMPLES && value <= MAX_SKY_SAMPLES ? std::string() : "an integer from 16 to 1024";
    if (name == "indirect_resolution")
        return std::isfinite(value) && value >= MIN_INDIRECT_RESOLUTION && value <= MAX_INDIRECT_RESOLUTION ? std::string() : "0.5 to 32";
    if (name == "probe_spacing")
        return std::isfinite(value) && value >= MIN_PROBE_SPACING && value <= MAX_PROBE_SPACING ? std::string() : "0.5 to 16";
    if (name == "max_probes")
        return integer && value >= MIN_MAX_PROBES && value <= MAX_MAX_PROBES ? std::string() : "an integer from 64 to 16384";
    if (name == "reflection_bounces")
        return integer && value >= MIN_REFLECTION_BOUNCES && value <= MAX_REFLECTION_BOUNCES ? std::string() : "an integer from 1 to 3";
    return "not a bake setting";
}
