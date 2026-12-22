// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKER_H
#define LIGHTBAKER_H

// The light baker (docs/specs/S105-baked-dynamic-lighting.md R19-R26, R28, R37, R46-R48): a pure,
// deterministic CPU function from a LightBakeInput to a BakedLightingData, with a report and the
// data the findings are made from. It reads no ECS, GPU, clock or file, so it runs in a job and in
// a unit test alike; the work runs on the job system's Background lane.
//
// Conventions beyond BakedLightingData.h's:
//   - lights are stored sorted by entity number; receivers by entity, then submesh;
//   - a mask component outside every range of its channel's lights is 0;
//   - a bounce factor is the bounce irradiance divided by pi per unit light intensity, so the
//     receiver's outgoing light is albedo * factor (R49), as the direct path's BRDF_lambertian
//     gives albedo / pi * irradiance;
//   - a scene with no receiver has pageCount 0 and no layers.

#include "lighting/LightBakeInput.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor {

    // The phases a bake reports progress by (R28). WRITE is the baker's assembly of the layers
    // (dilation, encoding); the editor's file write follows it.
    // INDIRECT, PROBES and REFLECTION_PROBES: docs/specs/baked-probes-and-indirect.md R30
    enum class LightBakePhase : uint8_t { COLLECT, PACK, DIRECT, DEPTH_TILES, BOUNCE, WRITE, INDIRECT, PROBES, REFLECTION_PROBES };
    inline constexpr int LIGHT_BAKE_PHASE_COUNT = 9;
    const char* lightBakePhaseName(LightBakePhase phase);   // "collect", "pack", ...

    struct LightBakeOptions {
        const std::atomic<bool>* cancel = nullptr;      // polled often; true ends the bake with CANCELLED
        // the phase and the fraction of it done, 0..1; called from the baking thread
        std::function<void(LightBakePhase phase, float fraction)> progress;
        int workers = 0;                                // threads to trace on, the caller's included; 0: every worker
    };

    enum class LightBakeError : uint8_t {
        NONE,
        CANCELLED,
        ATLAS_FULL,     // R20: the receivers do not fit; findings.suggestedTexelsPerMeter says what would
        INVALID_INPUT,  // a setting out of its range, a light without a range, an index past its vertices
        PROBES_OVER_MAX // docs/specs/baked-probes-and-indirect.md R12: the Light Probe Groups alone exceed Max Light Probes
    };

    // What R28's report counts (the memory and file sizes are the editor's to add)
    struct LightBakeReport {
        bool ranDirty = false;          // false: a full bake ran
        std::string reason;             // why a full bake ran when dirty was asked, or "stale lights only"

        uint32_t lightsBaked = 0;       // lights that ended BAKED
        uint32_t lightsRetraced = 0;    // lights traced by this run (all of them in a full bake)
        uint32_t lightsOverflowed = 0;
        uint32_t receivers = 0;
        uint64_t texels = 0;            // receiver texels covered by a triangle
        int pages = 0;
        int pageSize = 0;
        int channelsUsed = 0;
        int channelsMax = 0;
        int bounceChannelsUsed = 0;
        int bounceChannelsMax = 0;
        int depthTiles = 0;
        int depthAtlasSize = 0;
        uint64_t raysCast = 0;
        double seconds[LIGHT_BAKE_PHASE_COUNT] = {};

        // docs/specs/baked-probes-and-indirect.md R54
        bool indirectBaked = false;     // this run traced the indirect layers (false: none, or kept)
        bool indirectKept = false;
        int indirectLayers = 0;
        float indirectScale = 0.0f;
        uint32_t probesKept = 0;
        uint32_t probesDropped = 0;
        uint32_t probesPruned = 0;
        float probeSpacing = 0.0f;
        uint32_t reflectionProbesCaptured = 0;
        uint32_t reflectionProbesKept = 0;
    };

    // A light without a channel (R22, R47): the lights holding the channels it needed, and a
    // world position where they overlap
    struct LightBakeChannelOverflow {
        Entity light = 0;
        std::vector<Entity> collidedWith;
        Vector3 position;
    };

    enum class LightBakeUvProblem : uint8_t {
        MISSING,        // mesh_missing_lightmap_uv: no second UV set
        OUT_OF_RANGE,   // mesh_uv_overlap: a triangle leaves [0,1]^2
        OVERLAP         // mesh_uv_overlap: two triangles cover one texel centre
    };

    // A receiving submesh that bakes as a moving object instead (R15)
    struct LightBakeUvFinding {
        Entity entity = 0;
        uint32_t submesh = 0;
        LightBakeUvProblem problem = LightBakeUvProblem::MISSING;
    };

    // The facts LightBakeFindings turns into findings (R52)
    struct LightBakeFindingsData {
        std::vector<LightBakeChannelOverflow> channelOverflows;        // channel_overflow
        std::vector<LightBakeChannelOverflow> bounceChannelOverflows;  // bounce_channel_overflow
        std::vector<Entity> depthTileOverflows;                        // depth_tile_overflow
        std::vector<LightBakeUvFinding> uvProblems;
        bool atlasFull = false;                                        // atlas_full
        float suggestedTexelsPerMeter = 0.0f;   // with atlasFull: the largest density that fits, 0: none does
        std::vector<Entity> probeGroupsOverMax;                        // probes_over_max (R12)
    };

    // A Baked Reflection Probe's capture (R24-R26): six faces of sRGB RGBA8 texels (+X -X +Y -Y +Z
    // -Z, IBLEnvironment's convention), the editor writes them as a cube texture
    struct LightBakeReflectionCapture {
        Entity entity = 0;
        int resolution = 0;
        std::vector<uint8_t> faces[6];  // resolution^2 * 4 each, rows top to bottom
    };

    struct LightBakeResult {
        LightBakeError error = LightBakeError::NONE;
        std::string message;            // with an error: what went wrong and what fixes it
        BakedLightingData data;         // empty unless error is NONE
        LightBakeReport report;
        LightBakeFindingsData findings;
        // the probes this run captured (those kept from the previous bake have no faces here)
        std::vector<LightBakeReflectionCapture> reflectionCaptures;

        bool ok() const { return error == LightBakeError::NONE; }
    };

    class LightBaker {
    public:
        static LightBakeResult bake(const LightBakeInput& input, const LightBakeOptions& options = {});
        // Build once on the worker. The returned test owns its tree and takes world-space rays
        // (origin, unit direction, maximum distance), as vertexcolor::ApplyOptions does.
        static std::function<bool(const Vector3&, const Vector3&, float)> occlusionTest(const LightBakeInput& input);
    };

}

#endif
