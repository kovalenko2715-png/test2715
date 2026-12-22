// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

// What get_frame_times says next about its numbers (docs/specs/release-performance-and-gpu-quirks.md
// R34), and what the profiler's attribution says next (docs/specs/profiler-attribution.md R12, R23,
// R24, R26): apart from the tools so the rules are tested alone (ProfilingHints.*).

#include <cstdint>
#include <string>

namespace jasperengine::editor::mcp {

    // cpuMs: the frames' CPU ms (median); mainThreadCpuMs: the frame thread's CPU per frame from its
    // thread clock (< 0: unavailable, the web). "" when there is nothing to say.
    std::string frameTimesHint(double cpuMs, double mainThreadCpuMs);

    // get_cpu_profile's GC Alloc: the frame allocated frameBytes; luaRow is its top allocating
    // Deep Profile Lua row ("Lua main.lua:12"; "" when the frame has none). "" when nothing allocated.
    // deepLua: the frame has Deep Profile Lua rows (none of them allocated: the garbage is elsewhere)
    std::string gcAllocHint(uint64_t frameBytes, const std::string& luaRow, uint64_t rowBytes, uint32_t rowCalls, bool deepLua = false);

    // get_render_stats top_objects: its top row (model: the model file it draws, "" when none;
    // objects: the objects a batch row's draws merged, 1 for one object)
    std::string renderCostHint(const std::string& name, uint32_t entity, uint32_t draws, uint32_t shadowDraws, uint64_t triangles,
                               const std::string& model, uint32_t objects = 1);

    // get_frame_times asset_loads: the worst late read of the window
    std::string lateLoadHint(const std::string& path, uint64_t frame, double ms, double blockedMs, uint32_t repeat);

    // capture_profile load: the longest phase, and the asset that held the main thread longest
    // ("" when none did)
    std::string loadTimingHint(const std::string& phase, double phaseMs, const std::string& asset, double assetMainMs);

}
