// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#include "McpToolGroups.h"

#include <cstdlib>

namespace jasperengine::editor::mcp {

namespace {

std::vector<ToolGroupInfo> buildGroups() {
    // A spec adding tools registers them into its group (docs/mcp/conventions.md); a new group
    // is one row here plus, when it needs other limits than the defaults, one budget.json entry.
    // Order: tool_groups and the docs list them in this order.
    std::vector<ToolGroupInfo> groups = {
        {CORE_TOOL_GROUP, "Scenes, GameObjects, components, prefabs, play, views, scripts, assets, build: always listed."},
        {"assets_pipeline", "Asset GUIDs and dependencies, file watching, texture compression and import settings."},
        {"meshes", "Model import, compression, LODs and captures, mesh audit, render budgets, vertex colors. "
                   "Bake ambient occlusion on vertices (edit_mesh_colors with bake_ao) or as AO maps (bake_mesh_colors)."},
        {"data_safety", "Scene load reports and autosave backups."},
        {"diagnostics", "Jobs, memory, ECS, logging and crash/hang diagnostics."},
        {"editor_ux", "Undo history, command palette, layouts, search, bookmarks and Scene view tools."},
        {"profiling", "GPU/CPU timings, VRAM, frame passes and render statistics."},
        {"device", "Device tiers: detected GPU tier and why, thermal and memory state, overrides in effect, Play simulation. "
                   "A build on a phone or emulator: build_project run_device, run_build device (core)."},
        {"rendering_fx", "Shadow statistics and debug views, fog, clouds, post effects beyond the core set, material variants, light units and runtime decals in Play."},
        {"lighting", "Baked lighting, light presets and light effect checks."},
        {"splines", "Roads, walls, rivers, placement, terrain on splines (jasper://docs/splines)."},
        {"terrain", "Terrain edits (heights, paint, holes, import, foliage and trees), details (grass, rocks), stats, heightmap export, brush strokes; start with edit_terrain (jasper://docs/terrain)."},
        {"voxels", "Voxel Volumes: caves, overhangs, ground that digs; start with edit_voxels (jasper://docs/voxels)."},
        {"navigation", "Navigation meshes, agents, crowds and grid paths."},
        {"particles", "Particle processors, forces, trails, sub-emitters and render modes."},
        {"animation", "Blend spaces, state machines, layers, IK, retargeting and curves."},
        {"gameplay", "Character controller, buoyancy and input action maps."},
        {"physics", "Ragdolls, physics materials and physics queries in Play."},
        {"audio", "Audio Mixer, sound analysis, placeholders, sound search, Sound Events, Play capture and checks."},
        {"editor_tools", "Colour picker, curve editor, project templates, and the Recorder: movies, PNG sequences, screenshots from a "
                         ".input.json at several sizes."},
        {"vcs", "Version control: status, locks, commits and scene diffs."},
        {"testing", "The project's tests (Tests/*.test.lua): run, list, import player results, accept goldens (jasper://docs/testing)."},
        {"scripting", "Script hot reload and status, editor-script menus, numeric expressions, Data Assets, PlayerPrefs and save slots (user_settings)."},
        {"graphs", "Graph files (Procedural Materials and other node graphs): kinds, node catalog, read, validate, edit."},
        {"materials", "Procedural Materials: preview any material with checks, bake a graph to PNGs and a .material (jasper://docs/procedural-materials)."},
        {"html_ui", "HTML UI: preview exact frames without Play and watch for saves; interactive list, grid, tree and table views."},
        {"shipping", "Player runtimes, native plugins, build shader overrides, release prepare/verify, SteamPipe scripts and Steam Deck deploys."},
        // the pixel-art family's sprites (S44 adds the row; S45 and S47 add their tools)
        {"tilemaps", "Tilesets, Tile Rules and Tiled/LDtk import (jasper://docs/tilemaps)."},
        {"sprites", "Aseprite import settings, sprite atlases, and agent sprite drawing on .aseprite files (jasper://docs/sprites)."},
        // the pixel-art family's group: S42's check, S43's palettes, S51's font previews, S48's effect contact sheets, S46's cleanup and lints (pages named in pixel-art.md)
        {"pixel_art", "Pixel art: checks, lints, cleanup, palettes, fonts, effect contact sheets (jasper://docs/pixel-art)."},
        {"title_art", "Title Art documents (.titleart): library, edit, render, check, export."},
        {"localization", "String Tables: keys, translations, coverage, Play misses, CSV/XLIFF (jasper://docs/localization)."},
        {"vfx", "Visual Effects (.vfx): the library, read, edit with ops, preview with checks, bake (jasper://docs/vfx)."},
    };
    if (selftestGroupMode() > 0) {
        groups.push_back({"selftest", "Test-only group of the MCP tests (JASPER_MCP_SELFTEST_GROUP)."});
    }
    return groups;
}

} // namespace

int selftestGroupMode() {
    static const int mode = []() {
        const char* value = std::getenv("JASPER_MCP_SELFTEST_GROUP");
        if (!value || !*value) return 0;
        const int number = std::atoi(value);
        return number > 0 ? number : 0;
    }();
    return mode;
}

const std::vector<ToolGroupInfo>& toolGroups() {
    static const std::vector<ToolGroupInfo> groups = buildGroups();
    return groups;
}

const ToolGroupInfo* findToolGroup(const std::string& name) {
    const std::string key = name.empty() ? std::string(CORE_TOOL_GROUP) : name;
    for (const ToolGroupInfo& group : toolGroups()) {
        if (group.name == key) return &group;
    }
    return nullptr;
}

bool parseToolGroupList(const std::string& text, std::vector<std::string>& groups, std::string& error) {
    groups.clear();
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(',', start);
        if (end == std::string::npos) end = text.size();
        std::string name = text.substr(start, end - start);
        while (!name.empty() && (name.front() == ' ' || name.front() == '\t')) name.erase(name.begin());
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) name.pop_back();
        start = end + 1;
        if (name.empty()) continue;
        if (name == "all") {
            for (const ToolGroupInfo& group : toolGroups()) {
                if (group.name != CORE_TOOL_GROUP) groups.push_back(group.name);
            }
            continue;
        }
        if (!findToolGroup(name)) {
            std::string valid = "all";
            for (const ToolGroupInfo& group : toolGroups()) valid += ", " + group.name;
            error = "unknown tool group \"" + name + "\" (groups: " + valid + ")";
            return false;
        }
        if (name != CORE_TOOL_GROUP) groups.push_back(name);
    }
    return true;
}

}
