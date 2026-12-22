// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef BAKEDLIGHTINGDATA_H
#define BAKEDLIGHTINGDATA_H

// What a scene's bake holds (docs/specs/S105-baked-dynamic-lighting.md §6.3): the plain data the
// editor's baker writes, a .lightbake file stores, and the runtime and the renderer read. This
// header also fixes the conventions the baker (CPU) and the shaders (GLSL) must agree on: where
// a receiver's texels are, which layer and component a channel is, how a bounce factor is
// stored, and how a depth tile maps directions.
//
// The atlas. Pages are squares of pageSize texels. A receiver owns a block of
// (size + 2 * RECEIVER_PADDING) texels a side at (x, y) of its page; its lightmap UV (u, v) in
// [0,1] is the continuous texel position (x + RECEIVER_PADDING + u * size,
// y + RECEIVER_PADDING + v * size), texel centres at +0.5.
//
// The layers. One RGBA8 2D array, four channels a layer: the mask layers of every page first
// (page * maskLayersPerPage + channel / 4), then the bounce layers of every page
// (pageCount * maskLayersPerPage + page * bounceLayersPerPage + channel / 4), then the indirect
// layers of every page (docs/specs/baked-probes-and-indirect.md R7: pageCount * (maskLayersPerPage +
// bounceLayersPerPage) + page * indirectLayersPerPage), then the bounce colour layers of every page
// (R63: after the indirect layers, bounceColourLayersPerPage each); a channel's component is channel % 4
// (R, G, B, A).
//   - a mask component is the coverage (R21): 0 no ray reached the light, 255 every ray did;
//   - a bounce component is round(255 * sqrt(factor / the light's bounceScale)) (R47).
//     The factor is the bounce irradiance per unit light intensity divided by pi, so a receiver's
//     outgoing bounce light is albedo * factor (R49), as the direct path's BRDF_lambertian gives.
//   - an indirect texel's RGB is round(255 * sqrt(I / indirectScale)) per channel, I the indirect
//     light (irradiance from the sky, emission and their bounces, divided by pi: light to multiply
//     by albedo); its A is round(255 * V), V the sky visibility (encodeIndirect, decodeIndirect).
//   - a bounce colour texel's RGB is round(255 * sqrt(c)), c the colour the surfaces gave the bounce
//     light (the bounce lights' summed RGB over their summed largest components, each in 0..1); a
//     bounce channel then holds its light's largest component, so the drawn bounce is channel * c.
//     Without the layer (a version 1 file) the bounce is grey, as S105 baked it.
//
// A light probe's SH (R14, the per-object SH of includes/lights.glsl): sh[c] holds xyz and w of
// colour channel c, and dot(sh[c].xyz, n) + sh[c].w is the light it gives a surface of normal n.
//
// The depth atlas. One R16F 2D texture (half floats). A light's tile is
// (depthTileSize + 2) texels a side, at ((tile % tilesPerRow) * (depthTileSize + 2),
// (tile / tilesPerRow) * (depthTileSize + 2)), tilesPerRow = depthAtlasSize / (depthTileSize + 2);
// its inner texel (i, j) is at +1 +i, +1 +j and holds the distance from the light to the nearest
// occluder along octDecode(((i + 0.5) / depthTileSize, (j + 0.5) / depthTileSize)), divided by the
// light's baked range and clamped to 1 (1: nothing within range). The one-texel border holds the
// texels octWrap() names, so four taps around any inner position are valid.

#include "Export.h"
#include "ecs/Entity.h"
#include "lighting/LightingTypes.h"
#include "math/Vector2.h"
#include "math/Vector3.h"
#include "math/Vector4.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jasperengine {

    // The settings a bake ran with (SceneSettings keeps the scene's; S105 R83)
    struct BakedLightingSettings {
        float texelsPerMeter = 32.0f;   // 1..256
        int maxAtlasSize = 2048;        // 512, 1024, 2048 or 4096
        int maskChannels = 8;           // 4, 8, 12 or 16
        int bounceChannels = 4;         // 0, 4 or 8
        int bounceSamples = 32;         // 16..256
        int depthTileSize = 64;         // 32, 64 or 128

        // docs/specs/baked-probes-and-indirect.md R1, R10, R23
        bool indirect = false;          // Baked Indirect
        int indirectBounces = 2;        // 0..4
        int skySamples = 128;           // 16..1024 paths a gather point
        float indirectResolution = 4.0f;    // 0.5..32 gather points a metre
        LightProbeBakeMode lightProbes = LightProbeBakeMode::OFF;
        float probeSpacing = 2.0f;      // 0.5..16 m
        int maxProbes = 2048;           // 64..16384
        int reflectionBounces = 1;      // 1..3

        bool operator==(const BakedLightingSettings&) const = default;
        // the settings S105 had all at their defaults (a version 1 file's): its settings hash is S105's
        bool newSettingsAreDefault() const {
            const BakedLightingSettings defaults;
            return indirect == defaults.indirect && indirectBounces == defaults.indirectBounces && skySamples == defaults.skySamples &&
                   indirectResolution == defaults.indirectResolution && lightProbes == defaults.lightProbes &&
                   probeSpacing == defaults.probeSpacing && maxProbes == defaults.maxProbes &&
                   reflectionBounces == defaults.reflectionBounces;
        }
    };

    // One Mixed light of the bake
    struct BakedLight {
        Entity entity = 0;              // the entity number the scene file stores (R85)

        // its bake inputs, as they were (R11, R30)
        Vector3 position;               // world
        float range = 0.0f;
        float sourceRadius = 0.0f;      // shadowSourceRadius, 0 with softShadows off
        bool softShadows = false;
        bool bounce = false;            // bakeBounce
        bool spot = false;
        Vector3 direction;              // world, unit; a spot light's (used by the bounce bake)
        float outerConeCos = -1.0f;     // a spot light's

        // what the bake gave it; -1: none
        int maskChannel = -1;
        int bounceChannel = -1;
        int depthTile = -1;
        float bounceScale = 0.0f;       // the largest bounce factor of its texels (the 8-bit scale)
        LightBakeState state = LightBakeState::BAKED;   // BAKED or OVERFLOWED

        // statistics for the report and get_lighting_info (editor only; a cook zeroes them)
        uint32_t texels = 0;            // receiver texels within its range
        float meanCoverage = 0.0f;      // over those texels, 0..1
        uint32_t receivers = 0;         // receivers it reaches
    };

    // A Mixed light reaching a receiver (R23)
    struct BakedReceiverLight {
        uint32_t light = 0;             // index into BakedLightingData::lights
        uint8_t meanCoverage = 0;       // over the receiver's texels, 0..255; 0: the light reaches it only by bounce
    };

    // One baked receiver: a submesh of a contributor with a valid lightmap UV set
    struct BakedReceiver {
        Entity entity = 0;              // the entity number the scene file stores
        uint32_t submesh = 0;
        float worldTransform[16] = {};  // column-major, as it was at the bake (R35)
        int page = 0;
        int x = 0;                      // the block's origin in its page, texels
        int y = 0;
        int size = 0;                   // the inner square's side, texels (the block is size + 2 * padding)
        std::vector<BakedReceiverLight> lights;
    };

    struct BakedContributorHash {
        Entity entity = 0;
        uint64_t hash = 0;
    };

    // A light probe (docs/specs/baked-probes-and-indirect.md R14): the light arriving at a point as an L1 SH
    struct BakedLightProbe {
        Vector3 position;               // world
        Vector4 sh[3];                  // per colour channel: xyz the linear part, w the constant (see the header)
        float skyVisibility = 1.0f;     // the fraction of the sphere's paths that reached the sky, 0..1
        bool group = false;             // placed by a Light Probe Group (never pruned)
    };

    // A Baked Reflection Probe's capture (R29)
    struct BakedReflectionProbe {
        Entity entity = 0;
        Vector3 position;               // world, where it was captured
        uint64_t inputsHash = 0;        // resolution, near and far clip, include sky, culling mask
        int resolution = 0;             // texels a face
        std::string texture;            // the cube texture, assets-relative
    };

    struct JASPERENGINE_API BakedLightingData {
        static constexpr uint32_t MAGIC = 0x4B424C4Au;   // "JLBK", little endian
        // 2: docs/specs/baked-probes-and-indirect.md R60 (version 1 files still load)
        static constexpr uint32_t VERSION = 2;

        BakedLightingSettings settings;
        LightBakeQuality quality = LightBakeQuality::FINAL;
        int64_t bakedAt = 0;            // seconds since the Unix epoch

        int pageSize = 0;               // texels a side, a power of two
        int pageCount = 0;              // 1..MAX_PAGES
        int maskLayersPerPage = 0;      // maskChannels / 4 in use
        int bounceLayersPerPage = 0;    // bounceChannels / 4 in use (0: no bounce light baked)
        int indirectLayersPerPage = 0;  // 1 with Baked Indirect, else 0
        int bounceColourLayersPerPage = 0;  // 1 when a bounce light's bounce is baked, else 0 (R63)
        float indirectScale = 0.0f;     // the largest indirect component of any texel (the 8-bit scale)

        std::vector<BakedLight> lights;
        std::vector<BakedReceiver> receivers;

        // RGBA8: layerCount() * pageSize * pageSize * 4 bytes, layer after layer, rows top to bottom
        // in texel order (row y of the atlas at byte offset y * pageSize * 4 of its layer)
        std::vector<uint8_t> layers;

        int depthAtlasSize = 0;         // texels a side; 0: no depth tiles
        int depthTileSize = 0;          // a tile's inner side
        std::vector<uint16_t> depth;    // half floats, depthAtlasSize * depthAtlasSize

        std::vector<BakedLightProbe> probes;
        float probeSpacing = 0.0f;      // the automatic grid's spacing the bake used (the blend's reach), 0: no probes
        std::vector<BakedReflectionProbe> reflectionProbes;
        uint64_t captureHash = 0;       // what every capture saw: the lights, the ambient and the sky (R29)

        // editor only: a cook drops them (R30, R86)
        std::vector<BakedContributorHash> contributors;
        uint64_t settingsHash = 0;
        std::vector<BakedContributorHash> materials;    // R35: each contributor's material hash
        uint64_t ambientHash = 0;
        double bakeSeconds = 0.0;
        uint32_t probesDropped = 0;     // candidates found inside geometry (R13)
        uint32_t probesPruned = 0;      // probes their neighbours reproduced (R15)

        int layerCount() const { return pageCount * (maskLayersPerPage + bounceLayersPerPage + indirectLayersPerPage + bounceColourLayersPerPage); }
        int maskLayer(int page, int channel) const { return page * maskLayersPerPage + channel / 4; }
        int bounceLayer(int page, int channel) const {
            return pageCount * maskLayersPerPage + page * bounceLayersPerPage + channel / 4;
        }
        int indirectLayer(int page) const {
            return pageCount * (maskLayersPerPage + bounceLayersPerPage) + page * indirectLayersPerPage;
        }
        int bounceColourLayer(int page) const {
            return pageCount * (maskLayersPerPage + bounceLayersPerPage + indirectLayersPerPage) + page * bounceColourLayersPerPage;
        }
        int depthTilesPerRow() const { return depthTileSize > 0 ? depthAtlasSize / (depthTileSize + 2) : 0; }
        bool empty() const { return lights.empty() && receivers.empty() && probes.empty() && reflectionProbes.empty(); }
        bool hasIndirect() const { return indirectLayersPerPage > 0 && pageCount > 0; }
    };

    // The .lightbake file (§6.3, R85), little endian, implemented in BakedLightingData.cpp:
    //   u32 MAGIC, u32 VERSION, u32 flags (bit 0: the editor section follows the receivers;
    //   bit 1: the payload is zstd), the settings, quality and bake time, the atlas, the lights,
    //   the receivers, [the editor section: settings hash, contributor hashes, per-light
    //   statistics], then u64 raw size, u64 stored size and the payload: `layers`, then `depth`.
    //   Version 2 (docs/specs/baked-probes-and-indirect.md §6.3) adds, after the atlas, the new
    //   settings and the indirect layers' count and scale; after the receivers, the probes, their
    //   spacing, the reflection probes and the capture hash; and to the editor section the material
    //   hashes, the ambient hash, the bake's seconds and the probes dropped and pruned.
    // The bytes are a pure function of the data and the compressor (R24).
    namespace bakedlighting {

        inline constexpr const char* FILE_EXTENSION = ".lightbake";

        enum class FileForm : uint8_t {
            Editor,     // everything (what a bake writes)
            Player      // without the contributor hashes, settings hash and per-light statistics (R86)
        };

        // Compresses the payload (zstd). The engine links only zstd's decoder, so the editor passes
        // one in (editor/cook/LightBakeCook.h); without one the payload is stored raw
        using PayloadCompressor = bool (*)(std::span<const uint8_t> raw, std::vector<uint8_t>& packed);

        // false, with the reason, when the data breaks the layout above (a size or an index out
        // of range): such data is never written
        JASPERENGINE_API bool validate(const BakedLightingData& data, std::string& error);
        JASPERENGINE_API bool encode(const BakedLightingData& data, FileForm form, PayloadCompressor compress,
                                     std::vector<uint8_t>& out, std::string& error);
        // Refuses a newer version naming both versions, and truncated or corrupt input; `out` is
        // left unchanged unless it succeeds
        JASPERENGINE_API bool decode(std::span<const uint8_t> bytes, BakedLightingData& out, std::string& error);
        // S03: through io::writeFileAtomic, the file left untouched when it already holds the bytes
        JASPERENGINE_API bool writeFile(const std::filesystem::path& file, const BakedLightingData& data, FileForm form,
                                        PayloadCompressor compress, std::string& error);
        // A player's and the editor's load, by the asset path the scene's reference holds, through
        // the engine's file IO (packs, the web's preloaded files, Android assets)
        JASPERENGINE_API bool loadFile(const std::string& path, BakedLightingData& out, std::string& error);

        // R86: the data a bake without these lights would give the runtime: their entries removed and
        // every receiver's light list re-indexed (a receiver keeps its place in the atlas). Returns
        // the entities removed, in the data's order
        JASPERENGINE_API std::vector<Entity> dropLights(BakedLightingData& data, const std::set<Entity>& lights);
        // R85: every key through `map` (old entity -> new); an entry whose entity the map lacks is
        // removed, a light's from the receivers' lists too
        JASPERENGINE_API void remapEntities(BakedLightingData& data, const std::unordered_map<Entity, Entity>& map);

        // R83: a scene's bake settings to the nearest allowed value (what Scene's setters store)
        JASPERENGINE_API float snapTexelsPerMeter(float value);
        JASPERENGINE_API int snapMaxAtlasSize(int value);
        JASPERENGINE_API int snapMaskChannels(int value);
        JASPERENGINE_API int snapBounceChannels(int value);
        JASPERENGINE_API int snapBounceSamples(int value);
        JASPERENGINE_API int snapDepthTileSize(int value);
        JASPERENGINE_API int snapIndirectBounces(int value);
        JASPERENGINE_API int snapSkySamples(int value);
        JASPERENGINE_API float snapIndirectResolution(float value);
        JASPERENGINE_API float snapProbeSpacing(float value);
        JASPERENGINE_API int snapMaxProbes(int value);
        JASPERENGINE_API int snapReflectionBounces(int value);
        // "off", "groups", "auto"; false for another name
        JASPERENGINE_API const char* lightProbeBakeModeName(LightProbeBakeMode mode);
        JASPERENGINE_API bool lightProbeBakeModeFromName(std::string_view name, LightProbeBakeMode& mode);
        // R83: "" when `value` is allowed for the setting `name` (the scene property name,
        // "bake_texels_per_meter", or bake_lighting's "texels_per_meter"), else what is allowed
        // ("512, 1024, 2048 or 4096"); "not a bake setting" for another name
        JASPERENGINE_API std::string settingProblem(std::string_view name, double value);

    }

    namespace bakedlighting {

        // A unit direction to the unit square (the octahedral map every depth tile uses)
        inline Vector2 octEncode(const Vector3& direction){
            const float sum = std::fabs(direction.x) + std::fabs(direction.y) + std::fabs(direction.z);
            if (sum <= 0.0f) return Vector2(0.5f, 0.5f);
            float x = direction.x / sum;
            float y = direction.y / sum;
            if (direction.z < 0.0f){
                const float ox = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
                const float oy = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
                x = ox;
                y = oy;
            }
            return Vector2(x * 0.5f + 0.5f, y * 0.5f + 0.5f);
        }

        // The unit square back to a unit direction (octEncode's inverse)
        inline Vector3 octDecode(const Vector2& uv){
            float x = uv.x * 2.0f - 1.0f;
            float y = uv.y * 2.0f - 1.0f;
            const float z = 1.0f - std::fabs(x) - std::fabs(y);
            if (z < 0.0f){
                const float ox = (1.0f - std::fabs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
                const float oy = (1.0f - std::fabs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
                x = ox;
                y = oy;
            }
            const float length = std::sqrt(x * x + y * y + z * z);
            return length > 0.0f ? Vector3(x / length, y / length, z / length) : Vector3(0.0f, 0.0f, 1.0f);
        }

        // A position just outside the unit square to the position inside it that shows the same
        // direction: the octahedral map continues across an edge mirrored about that edge's
        // middle. What a tile's border texels hold.
        inline Vector2 octWrap(Vector2 uv){
            if (uv.x < 0.0f){ uv.x = -uv.x; uv.y = 1.0f - uv.y; }
            else if (uv.x > 1.0f){ uv.x = 2.0f - uv.x; uv.y = 1.0f - uv.y; }
            if (uv.y < 0.0f){ uv.y = -uv.y; uv.x = 1.0f - uv.x; }
            else if (uv.y > 1.0f){ uv.y = 2.0f - uv.y; uv.x = 1.0f - uv.x; }
            return uv;
        }

        // A stored bounce component back to a bounce factor (R47)
        inline float decodeBounce(uint8_t stored, float bounceScale){
            const float s = static_cast<float>(stored) / 255.0f;
            return s * s * bounceScale;
        }

        inline uint8_t encodeBounce(float factor, float bounceScale){
            if (bounceScale <= 0.0f || factor <= 0.0f) return 0;
            const float s = std::sqrt(factor / bounceScale);
            return static_cast<uint8_t>(std::lround((s < 1.0f ? s : 1.0f) * 255.0f));
        }

        // An indirect component (docs/specs/baked-probes-and-indirect.md R7): the same square-root
        // form as a bounce component, with the bake's indirectScale
        inline uint8_t encodeIndirect(float light, float indirectScale){ return encodeBounce(light, indirectScale); }
        inline float decodeIndirect(uint8_t stored, float indirectScale){ return decodeBounce(stored, indirectScale); }
        inline uint8_t encodeVisibility(float visibility){
            const float v = visibility < 0.0f ? 0.0f : (visibility > 1.0f ? 1.0f : visibility);
            return static_cast<uint8_t>(std::lround(v * 255.0f));
        }

        // The light an L1 SH gives a surface of normal n, per channel (R14), never negative
        inline Vector3 evaluateSh(const Vector4 sh[3], const Vector3& n){
            float rgb[3];
            for (int c = 0; c < 3; c++){
                const float value = sh[c].x * n.x + sh[c].y * n.y + sh[c].z * n.z + sh[c].w;
                rgb[c] = value > 0.0f ? value : 0.0f;
            }
            return Vector3(rgb[0], rgb[1], rgb[2]);
        }

    }

}

#endif
