// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef RenderCost_h
#define RenderCost_h

// Render Cost per GameObject (docs/specs/profiler-attribution.md R7): a view's frame, from its pass
// list and draw list, rolled up per GameObject. A draw that merged several objects (Dynamic Batching,
// automatic GPU instancing) is a batch row of its own, named by its first object and counting the
// objects it drew, never charged to that one object; draws no GameObject issued (sky,
// post-processing, overlays, UI) are the unattributed row, so the rows and it add up to the executed
// passes' draws and triangles.

#include "Export.h"
#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine {

    struct PassList;
    class Scene;

    // the kind of a pass by its label (the counters of get_render_stats' draw_calls_by_pass)
    enum class RenderPassKind : uint8_t { Main, Shadow, Depth, Other };
    JASPERENGINE_API RenderPassKind renderPassKind(const char* label);

    struct RenderCostRow {
        const void* scene = nullptr;
        Entity entity = NULL_ENTITY;
        uint32_t draws = 0;         // colour and other passes
        uint32_t shadowDraws = 0;
        uint32_t depthDraws = 0;    // depth pre-pass and G-buffer
        uint32_t batchedDraws = 0;  // of all these, the ones that merged several objects
        uint64_t triangles = 0;     // every pass's
        // a batch row: the draws that merged objects, headed by `entity`; `objects` the most one of
        // its draws merged (1 for an object's own row)
        bool batch = false;
        uint32_t objects = 1;
        uint32_t allDraws() const { return draws + shadowDraws + depthDraws; }
    };

    enum class RenderCostMetric : uint8_t { Draws, Triangles, ShadowDraws };
    JASPERENGINE_API const char* renderCostMetricKey(RenderCostMetric metric);     // draws, triangles, shadow_draws
    JASPERENGINE_API const char* renderCostMetricLabel(RenderCostMetric metric);   // Draw Calls, Triangles, Shadow Draws
    JASPERENGINE_API bool renderCostMetricFromKey(const char* key, RenderCostMetric& metric);
    // Draw Calls are the colour, depth and other passes' draws (the shadow maps' are Shadow Draws), in
    // the sort, the MCP `draws` field, the Objects table and the tint alike
    JASPERENGINE_API double renderCostValue(const RenderCostRow& row, RenderCostMetric metric);
    // the Render Cost Draw Mode's ramp at `t` (0 cheap .. 1 the frame's most): blue, green,
    // yellow, red, as linear RGB
    JASPERENGINE_API void renderCostColor(float t, float rgb[3]);

    struct RenderCostFrame {
        uint64_t frame = 0;
        std::vector<RenderCostRow> rows;    // one per (scene, entity), in first-draw order
        RenderCostRow unattributed;
        uint32_t draws = 0;                 // the executed passes' draws
        uint64_t triangles = 0;
        bool drawList = false;              // the frame had its draw list (else only totals)
    };

    namespace RenderCost {
        JASPERENGINE_API RenderCostFrame build(const PassList& list);
        // the model file a GameObject draws: its own Model's, or its nearest ancestor's (a model's
        // mesh nodes are its children); "" none
        JASPERENGINE_API std::string modelPathOf(Scene* scene, Entity entity);
        // the rows sorted by a metric, most first (ties: more draws of any kind, then first drawn)
        JASPERENGINE_API void sort(std::vector<RenderCostRow>& rows, RenderCostMetric metric);
    }

}

#endif /* RenderCost_h */
