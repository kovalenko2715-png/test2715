// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#ifndef LIGHTBAKEFINDINGS_H
#define LIGHTBAKEFINDINGS_H

// The one source of baked lighting's findings (docs/specs/S105-baked-dynamic-lighting.md R50-R52): the
// Lighting window, the Inspector's help boxes, get_lighting_info, the bake report and the screenshot
// finding all read computeLightBakeFindings. Computed when asked (a window is open, a tool is
// called), never per frame, and only in the editor: a player has no findings. Each finding's fix
// names the control a person uses and the tool call an agent makes.

#include "ecs/Entity.h"
#include "lighting/BakedLightingData.h"
#include "lighting/LightBaker.h"
#include "lighting/LightBakeStaleness.h"
#include "mcp/McpJson.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {

    class Project;

    enum class LightBakeFindingSeverity : uint8_t { Info, Warning, Error };   // (not ERROR: wingdi.h defines it)
    const char* lightBakeFindingSeverityName(LightBakeFindingSeverity severity);   // "info", "warning", "error"

    // R52's codes, in its table's order (the order findings come in)
    inline constexpr const char* LIGHT_BAKE_FINDING_CODES[] = {
        "not_baked", "bake_stale", "bake_is_preview", "no_contributors", "mesh_missing_lightmap_uv", "mesh_uv_overlap",
        "contributor_can_move", "channel_overflow", "bounce_channel_overflow", "depth_tile_overflow", "atlas_full",
        "memory_over_budget", "texel_density_low", "light_demoted", "variant_without_baked_lighting", "effect_flash_rate",
        // docs/specs/baked-probes-and-indirect.md R36-R39
        "indirect_stale", "reflection_probe_stale", "probe_coverage_gap", "probes_over_max"};

    struct LightBakeFix {
        std::string control;            // what a person clicks ("Lighting window > Generate Lighting")
        std::string tool;               // the tool call that resolves it
        mcp::Json arguments = mcp::Json::object();
    };

    struct LightBakeFinding {
        std::string code;
        LightBakeFindingSeverity severity = LightBakeFindingSeverity::Info;
        Entity entity = NULL_ENTITY;    // NULL_ENTITY: the scene's
        std::string message;
        mcp::Json details = mcp::Json::object();
        LightBakeFix fix;
    };

    // A material R55's fallback drew without baked lighting (the renderer's list)
    struct LightBakeVariantFallback {
        Entity entity = NULL_ENTITY;
        uint32_t submesh = 0;
        std::string material;
    };

    // R59: bytes a bake holds in memory over these warns, per platform family
    inline constexpr uint64_t LIGHT_BAKE_BUDGET_MOBILE = 16ull << 20;
    inline constexpr uint64_t LIGHT_BAKE_BUDGET_WEB = 32ull << 20;
    inline constexpr uint64_t LIGHT_BAKE_BUDGET_DESKTOP = 96ull << 20;
    // what the bake's textures take in memory (RGBA8 layers and the R16F depth atlas: the same in
    // every family until per-family compression exists)
    uint64_t lightBakeMemoryBytes(const BakedLightingData& data);

    struct LightBakeFindingsInput {
        const Scene* scene = nullptr;
        const Project* project = nullptr;               // the fixes' model paths (project-relative)
        bool playing = false;                           // light_demoted only shows in Play
        const BakedLightingData* data = nullptr;        // the scene's bake, null: none
        const LightBakeStaleness* staleness = nullptr;  // for `data` (computeLightBakeStaleness)
        // the facts of the scene's last bake this session (its overflows' partners and places, its
        // UV problems, atlas_full), null: none
        const LightBakeFindingsData* lastBake = nullptr;
        std::vector<LightBakeVariantFallback> fallbacks;
        // the receivers' world areas (texel_density_low), by receiver index of `data`; empty: read
        // from the meshes
        std::vector<double> receiverAreas;
    };

    class LightBakeFindings {
    public:
        // The renderer's R55 fallbacks of a scene (RenderSystem::getBakedLightingFallbacks); none
        // without a provider
        using FallbacksFn = std::function<std::vector<LightBakeVariantFallback>(Scene& scene)>;
        static void setFallbacksProvider(FallbacksFn provider);
        static std::vector<LightBakeVariantFallback> fallbacksOf(Scene& scene);

        // Every finding of the scene, in R52's order, then by entity
        static std::vector<LightBakeFinding> compute(const LightBakeFindingsInput& input);
    };

}

#endif
