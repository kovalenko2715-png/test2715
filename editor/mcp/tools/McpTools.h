// (c) Eduardo Doria and contributors
// SPDX-License-Identifier: MIT

#pragma once

#include "ecs/Entity.h"
#include "mcp/McpJson.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
}

namespace jasperengine::editor::texsynth {
    struct Image;
}

namespace jasperengine::editor::mcp {

    class McpRegistry;
    class McpContext;
    class McpCall;

    // A search result's next step when its query matches editor tools this session does not list
    // (a group it has not enabled): adds "editor_tools" [{tool, group, enable}] and "next" to data,
    // and the next step to text (DocsTools.cpp). The searches agents look in call it.
    void addUnlistedTools(const std::shared_ptr<McpCall>& call, const std::string& query, std::string& text, Json& data);

    // Grid tilemaps in edit_tilemap and get_tilemap (S50, TilemapGridTools.cpp): true when the call
    // was a Grid, a Tilemap Layer or a new grid tilemap and has been answered
    namespace tilemapgridtools {
        bool editTilemapGrid(const std::shared_ptr<McpCall>& call);
        bool getTilemapGrid(const std::shared_ptr<McpCall>& call);
    }

    // Every tool, resource and prompt of the editor, in tools/list order (McpTools.cpp).
    // Side-effect free: needs no App and does no I/O, so the CLI builds the same registry
    // offline (`jasperengine-editor call --help`, list-tools) as the server does at start.
    void buildToolRegistry(McpRegistry& registry);

    // Tool registrations grouped by editor feature. A new one is also added to the module
    // table of buildToolRegistry (McpTools.cpp), which names its docs section and group.
    void registerCoreTools(McpRegistry& registry);
    void registerProjectTools(McpRegistry& registry);
    void registerSceneTools(McpRegistry& registry);
    void registerEntityTools(McpRegistry& registry);
    void registerComponentTools(McpRegistry& registry);
    void registerPrefabTools(McpRegistry& registry);
    void registerPlayTools(McpRegistry& registry);
    void registerViewTools(McpRegistry& registry);
    void registerSceneViewTools(McpRegistry& registry);   // S26
    void registerShadowTools(McpRegistry& registry);
    void registerConsoleTools(McpRegistry& registry);
    // DataTools.cpp: user_settings (the UserSettings / PlayerPrefs store)
    void registerDataTools(McpRegistry& registry);
    // AudioTools.cpp: audio_mixer (the project's Audio Mixer asset)
    void registerAudioTools(McpRegistry& registry);
    void registerAudioSessionTools(McpRegistry& registry);
    void registerSoundTools(McpRegistry& registry);
    // SoundEventTools.cpp: edit_sound_event (Sound Events, docs/specs/S37-sound-events.md)
    void registerSoundEventTools(McpRegistry& registry);
    // get_asset_info's block of a .soundevent
    nlohmann::json soundEventInfo(Project* project, const std::filesystem::path& file);
    // DataAssetTools.cpp: edit_data_asset (Data Assets, docs/specs/S95-lua-runtime-gaps.md REQ-24)
    void registerDataAssetTools(McpRegistry& registry);
    // get_asset_info's block of a .dataasset: its class, values and problems
    nlohmann::json dataAssetInfo(Project* project, const std::filesystem::path& file);
    void registerScriptTools(McpRegistry& registry);
    void registerScriptDebugTools(McpRegistry& registry);
    void registerAssetTools(McpRegistry& registry);
    void registerMaterialsLightingTools(McpRegistry& registry);
    void registerAssetIdentityTools(McpRegistry& registry);
    // S14: texture import settings and cooks (in AssetTools.cpp)
    void registerTextureTools(McpRegistry& registry);
    void registerMeshTools(McpRegistry& registry);
    void registerDocsTools(McpRegistry& registry);
    void registerBuildTools(McpRegistry& registry);
    void registerPublishTools(McpRegistry& registry);   // S30
    // BuildProfileTools.cpp: edit_build_profile (build-profiles), registered with the publish tools
    void registerBuildProfileTools(McpRegistry& registry);
    // BundleTools.cpp: edit_bundle (content-bundles R44), registered with the publish tools
    void registerBundleTools(McpRegistry& registry);
    void registerWorldTools(McpRegistry& registry);
    // spatial-queries: query_physics (PhysicsQueryTools.cpp)
    void registerPhysicsQueryTools(McpRegistry& registry);
    // AnimatorTools.cpp: edit_animator (Animator Controllers, anim layers spec 11.5)
    void registerAnimatorTools(McpRegistry& registry);
    void registerLatticeTools(McpRegistry& registry);
    void registerHtmlUiTools(McpRegistry& registry);
    void registerUiFrameTools(McpRegistry& registry);
    void stopUiFramePreviews();
    void registerUiEffectTools(McpRegistry& registry);
    void registerSynthesisTools(McpRegistry& registry);
    void registerPlacementTools(McpRegistry& registry);
    void registerPhysicsQueryTools(McpRegistry& registry);
    void registerVatTools(McpRegistry& registry);
    void registerAnimationQualityTools(McpRegistry& registry);   // S77: check_animation, optimize_animation
    void registerSpriteNormalsTools(McpRegistry& registry);
    // SpriteTools.cpp: the sprites group (S44's Aseprite import; S45 atlases, S47 drawing)
    void registerSpriteTools(McpRegistry& registry);
    void registerSpriteAtlasTools(McpRegistry& registry);
    void registerSpriteDrawTools(McpRegistry& registry);   // S47

    // PlacementTools.cpp: puts back the preview poses a place_with_physics screenshot shows for a
    // few frames (App::stopTransientPreviews: before a save or Play)
    void stopPlacementPreviews(Project* project);
    // control_animator's edit-mode previews end (the scene goes back): before a save or Play
    void stopAnimatorPreviews(Project* project);

    // SynthesisTools.cpp: the jasper.synthesis recipe of a PNG for get_asset_info / view_asset:
    // {role, mode, quality, seed, size, sources: [{role, path, state}], sources_changed,
    // sources_missing} plus, with full, the raw recipe and `regenerate` (synthesize_texture
    // arguments reproducing it); null when the file has no recipe
    Json synthesisAssetInfo(Project* project, const std::filesystem::path& file, bool full);
    // " Synthesized (tileable, balanced, seed 7, role primary); sources unchanged." or ""
    std::string synthesisAssetText(const Json& info);
    void registerEcsTools(McpRegistry& registry);
    void registerDiagnosticsTools(McpRegistry& registry);
    void registerAtmosphereTools(McpRegistry& registry);
    void registerLightingTools(McpRegistry& registry);   // S105 (LightingTools.cpp): bake_lighting, apply_light_preset, get_lighting_info

    // set_properties' next after an edit that made a baked light stale (S105 R77, LightingTools.cpp):
    // the scene's staleness before the edit, compared after it, so free fields (colour, intensity,
    // effect) never earn one. A scene without a bake takes no snapshot.
    namespace lightingtools {
        struct BakeBaseline {
            bool active = false;
            std::map<Entity, std::pair<int, uint32_t>> lights;   // state, stale reason bits
        };
        BakeBaseline bakeBaseline(Project* project, uint32_t sceneId);
        // "" when no baked light went stale
        std::string bakeNext(Project* project, uint32_t sceneId, const BakeBaseline& before);
    }
    // #1066: a camera of a 2D scene draws without a depth test (CreateEntityCmd), so meshes keep their
    // sorting order whatever their distance; turned perspective, that surprises (an orthographic one
    // ordering by Sorting Layer is what a 2D scene is for). The next naming depthTest for a perspective
    // camera without one in a 2D scene, else "" (SceneTools.cpp); create_entity (a mesh) and
    // set_properties (camera.type) give it.
    std::string depthTest2DNext(SceneProject* scene, Entity camera);
    void registerProfilerTools(McpRegistry& registry);
    // docs/specs/scene-rendering-controls.md R45: edit_decals (DecalTools.cpp, group rendering_fx)
    void registerDecalTools(McpRegistry& registry);
    // S54: capture_model_lods (group meshes, shared with S53's model import tools)
    void registerMeshLodTools(McpRegistry& registry);
    void registerMeshColorTools(McpRegistry& registry);   // V1 (vertex colors)
    void registerDeviceTools(McpRegistry& registry);
    void registerScriptingTools(McpRegistry& registry);
    void registerGraphTools(McpRegistry& registry);
    void registerLocalizationTools(McpRegistry& registry);   // game-ui-localization.md (LocalizationTools.cpp): edit_string_table
    void registerTerrainGenerationTools(McpRegistry& registry);
    void registerProceduralMaterialTools(McpRegistry& registry);
    void registerGameplayTools(McpRegistry& registry);
    void registerSplineTools(McpRegistry& registry);
    void registerVoxelTools(McpRegistry& registry);
    void registerTerrainTools(McpRegistry& registry);
    // T4: edit_terrain_world, registered by registerTerrainTools (its module and group)
    void registerTerrainWorldTools(McpRegistry& registry);
    void registerParticleTools(McpRegistry& registry);
    void registerAnimatorTools(McpRegistry& registry);
    // S27: the editor tools (group editor_tools) and the Project Hub's core tools
    void registerEditorToolsTools(McpRegistry& registry);
    // S80: diff_images (editor_tools) and the title_art group
    void registerImageDiffTools(McpRegistry& registry);
    // project-test-runner: run_tests (group testing)
    void registerTestTools(McpRegistry& registry);
    void registerTitleArtTools(McpRegistry& registry);
    // VFX R90-R99: the vfx group (VfxTools.cpp, VfxToolsRender.cpp)
    void registerVfxTools(McpRegistry& registry);
    void registerHubTools(McpRegistry& registry);

    void registerPoseTools(McpRegistry& registry);

    // VatTools.cpp (vertex animation spec 6): the .vat parts of the asset tools.
    // get_asset_info of a .vat: data.vertex_animation = {guid, mode, mesh, layout, bounds, clips,
    // sockets, stats, recipe, warnings, staleness, stale, rebake?, users}; `text` gets a summary.
    // False (data.error, data.fix) when it doesn't parse.
    bool vatAssetInfo(Project* project, const std::filesystem::path& file, Json& data, std::string& text);
    // a .titleart's part of get_asset_info (canvas, layer counts, fonts with missing ones, outputs
    // with freshness, problems) and what view_asset shows of it (its fresh main output, else a
    // render); false with `error`
    bool titleArtAssetInfo(Project* project, const std::filesystem::path& file, Json& data, std::string& text);
    // a baked PNG's Title Art recipe: {source, guid, output, status, frame, scale}; null when it has none
    Json titleArtBakedPngInfo(Project* project, const std::filesystem::path& file);
    bool titleArtViewImage(Project* project, const std::filesystem::path& file, int maxSize, texsynth::Image& out, std::string& label,
                           std::string& error);
    // the Vertex Animators of the open scenes and prefab stages using a .vat: [{scene, entity}]
    Json vatUsers(Project* project, const std::string& vatRelative);
    // write_file of a .vat: false + error when it doesn't parse, VatDocument::normalize refuses it,
    // or it changes a generated field of the existing file (VatDocument::generatedChange: the
    // rebake message); `warnings` the lenient reader's
    bool checkVatText(Project* project, const std::filesystem::path& file, const std::string& content,
                      std::vector<std::string>& warnings, std::string& error);

    // SpriteNormalsTools.cpp (sprite normals Phase 3, 3.9): the sprite normal map parts of the asset
    // tools. A PNG with a jasper.spritenormals recipe: {sprite_normals: {role, source: {path, kind,
    // entity?, state: fresh|changed|missing|invalid}, preset, frames: {from, count}, outputs, stale}}
    // plus, with full, the raw recipe and `regenerate` (generate_sprite_normals arguments writing it
    // again); a garbled recipe {sprite_normals: {error}}. Another image whose default-name normal map
    // (<stem>_normal.png, <stem>_sheet_normal.png) was made from it: {normal_map: {path, stale}}.
    // Null otherwise.
    Json spriteNormalsAssetInfo(Project* project, const std::filesystem::path& file, bool full);
    // " Sprite normal map (normal, preset default) of assets/hero.png; source unchanged.",
    // " Its normal map: assets/hero_normal.png (up to date)." or ""
    std::string spriteNormalsAssetText(const Json& info);
    // a changed image (file sync, auto-sync): the normal maps made from it (the default-name probe
    // and the check cache's index, no scan) whose source changed or went missing go to `problems`
    // ({path: <normal map>, message})
    void spriteNormalsFileChanged(Project* project, const std::filesystem::path& path, Json& problems);

    // the pose documents' files-written hook (their writes reach the asset database and the
    // Project window like any MCP file change): installed once, when the MCP context exists
    void installPoseSyncHook(McpContext& context);

    void registerOrganisationTools(McpRegistry& registry);
    void registerNavigationTools(McpRegistry& registry);
    void registerVcsTools(McpRegistry& registry);   // S29 (VcsTools.cpp)
    void registerTilesetTools(McpRegistry& registry);   // S50 (TilesetTools.cpp): edit_tileset, import_tilemap
    void registerTileRulesTools(McpRegistry& registry);   // S106 (TileRulesTools.cpp): edit_tile_rules
    void registerLevelCheckTools(McpRegistry& registry);   // S106 (LevelCheckTools.cpp): check_level
    void registerPaletteTools(McpRegistry& registry);   // S43 (PaletteTools.cpp): edit_palette, apply_palette
    void registerPixelArtTools(McpRegistry& registry);   // S42 (PixelArtTools.cpp): check_pixel_art
    void registerPixelFxTools(McpRegistry& registry);   // S48 (PixelFxTools.cpp): capture_contact_sheet
    void registerPixelArtCleanupTools(McpRegistry& registry);   // S46 (PixelArtCleanupTools.cpp): fix_pixel_art, lint_pixel_art

    // list_assets search and saved searches (OrganisationTools.cpp): an R20 search over the asset
    // index, as {entries: [{path, type, guid?, labels?}], total, truncated, query}; *error for a bad re:
    Json searchAssetsJson(Project* project, const std::string& query, const std::string& folder, size_t limit, std::string& error);

}
