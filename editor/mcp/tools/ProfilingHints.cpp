// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "ProfilingHints.h"

#include <cstdio>

namespace jasperengine::editor::mcp {

std::string frameTimesHint(double cpuMs, double mainThreadCpuMs){
    // the frame's CPU time counts its waits; the thread clock only what the thread computed
    if (mainThreadCpuMs < 0.0 || cpuMs <= 0.0 || mainThreadCpuMs >= 0.6 * cpuMs)
        return std::string();
    return "The frame thread waits more than it computes (driver, locks, I/O): see get_gpu_passes and the Timeline's Wait band.";
}

namespace {
    std::string hintBytesText(uint64_t bytes){
        char text[32];
        if (bytes >= 1024ull * 1024ull)
            std::snprintf(text, sizeof(text), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
        else if (bytes >= 1024ull)
            std::snprintf(text, sizeof(text), "%.1f KB", (double)bytes / 1024.0);
        else
            std::snprintf(text, sizeof(text), "%llu B", (unsigned long long)bytes);
        return text;
    }

    std::string hintMsText(double ms){
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f ms", ms);
        return text;
    }
}

std::string gcAllocHint(uint64_t frameBytes, const std::string& luaRow, uint64_t rowBytes, uint32_t rowCalls, bool deepLua){
    if (frameBytes == 0)
        return std::string();
    if (luaRow.empty() && deepLua)
        return "The frame allocated " + hintBytesText(frameBytes) + " of Lua memory outside the Lua callbacks' own scopes: "
               "sort the tree by alloc to find the scope that made it.";
    if (luaRow.empty())
        return "The frame allocated " + hintBytesText(frameBytes) + " of Lua garbage, but no Lua callback has a row: recapture with "
               "capture_profile deep_lua: true to name the function.";
    return luaRow.substr(luaRow.rfind(' ') + 1) + " allocated " + hintBytesText(rowBytes) + " in " + std::to_string(rowCalls) +
           " allocations this frame (of " + hintBytesText(frameBytes) + "): reuse its tables and vectors across frames instead of making new "
           "ones in each call, then recapture to compare alloc_bytes.";
}

std::string renderCostHint(const std::string& name, uint32_t entity, uint32_t draws, uint32_t shadowDraws, uint64_t triangles,
                           const std::string& model, uint32_t objects){
    std::string text;
    if (objects > 1){
        // a batch: the cost is its objects' together, not its first one's
        text = "A batch of " + std::to_string(objects) + " objects headed by \"" + name + "\" (entity " + std::to_string(entity) +
               ") costs the most: " + std::to_string(draws) + " draws, " + std::to_string(shadowDraws) + " shadow draws, " +
               std::to_string(triangles) + " triangles for all of them. Their shared mesh and material set the cost: ";
        text += !model.empty() ? "inspect_models {paths: [\"" + model + "\"]} and set_model_import_settings (generate_lods) cut it for every one, "
                                 "or draw fewer of them."
                               : "a lighter shared mesh or fewer of them cut it.";
        return text;
    }
    text = "\"" + name + "\" (entity " + std::to_string(entity) + ") costs the most: " + std::to_string(draws) + " draws, " +
           std::to_string(shadowDraws) + " shadow draws, " + std::to_string(triangles) + " triangles. ";
    if (!model.empty())
        text += "inspect_models {paths: [\"" + model + "\"]} shows its LODs and triangles; set_model_import_settings reduces them "
                "(generate_lods, mesh_compression).";
    else
        text += "inspect_models shows the scene's models by triangles; set_model_import_settings adds LODs to the heavy ones.";
    if (shadowDraws > draws)
        text += " Most of its draws are shadow draws: turn off Cast Shadows where they do not show.";
    return text;
}

std::string lateLoadHint(const std::string& path, uint64_t frame, double ms, double blockedMs, uint32_t repeat){
    std::string text = path + " loaded during gameplay in frame " + std::to_string(frame) + " (" + hintMsText(ms) + ", " + hintMsText(blockedMs) +
                       " on the main thread";
    if (repeat > 1)
        text += ", read " + std::to_string(repeat) + " times";
    return text + "): reference it from the scene so it loads with the scene (and with SceneManager.preloadScene), or preload it "
                  "from Lua before it is needed (AudioSystem.preload for a sound).";
}

std::string loadTimingHint(const std::string& phase, double phaseMs, const std::string& asset, double assetMainMs){
    std::string text = phase + " took the longest (" + hintMsText(phaseMs) + ").";
    if (!asset.empty())
        text += " " + asset + " held the main thread " + hintMsText(assetMainMs) +
                ": load it asynchronously (Project Settings > Async Loading) or preload it with SceneManager.preloadScene.";
    else if (phase == "Load Assets")
        text += " See top_assets for the largest reads; smaller textures (set_texture_import) load faster.";
    else if (phase == "Build Scenes" || phase == "Start Scripts")
        text += " Move work out of scripts' init and start into later frames.";
    return text;
}

}
