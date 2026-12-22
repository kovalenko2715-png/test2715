// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// S106's map import (docs/specs/S106-level-design.md R67 to R82, R141, R143, D12, §9): the plan's
// level-design view made real. An LDtk file becomes one Level per level (under a Level World per
// LDtk world when it has several levels), each with a Grid per cell size, Tilemap Layers (cells and
// baked tiles), Values layers of a generated Tile Rules asset, Rule layers or baked art, and Object
// Layers holding prefab instances whose script properties are the entities' fields. A Tiled map
// keeps S50's Grid and gains its Object Layers. The import's root carries a Map Import component
// whose ids pair every source id with its GameObject, so a linked map re-imports in place, matched
// by id. Main thread only; every apply and re-import is one undo step on the scene's history.
//
// S50's apply (TilemapImportApply.h) stays for the Grids an earlier import made (R81): they keep
// S50's mapping until "Upgrade Import" converts them.

#ifndef TILEMAP_LEVEL_IMPORT_APPLY_H
#define TILEMAP_LEVEL_IMPORT_APPLY_H

#include "tilemap/import/ImportPlan.h"
#include "tilemap/import/TilemapImportApply.h"

#include "component/MapImportComponent.h"
#include "ecs/Entity.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {
    class Project;
    struct SceneProject;
    enum class ComponentType : int;
}

namespace jasperengine::editor::tilemapimport {

    // R68: each Level a GameObject of the scene, or a prefab beside the scene with its instance
    enum class LevelsAs { Scene, Prefabs };

    struct MapImportOptions {
        Project* project = nullptr;
        uint32_t sceneId = 0;
        Entity parent = NULL_ENTITY;                // NULL_ENTITY: the scene's root
        std::filesystem::path mapFile;              // absolute, beneath the assets
        std::filesystem::path tilesetsDir;          // absolute; empty: next to the map
        std::string level;                          // LDtk: one level by name; "": every level
        bool linked = false;                        // R80
        LevelsAs levels = LevelsAs::Scene;
        MapAutoLayers autoLayers = MapAutoLayers::Baked;   // a linked import is always baked (R71)
        // R74's first step: identifier -> project-relative .prefab (the call's or the dialog's)
        std::map<std::string, std::string> prefabs;
        // the import as one prefab (S50's `prefab`): project-relative .prefab; empty: GameObjects
        std::filesystem::path prefab;
    };

    // R74: the prefab an identifier's objects become
    struct PrefabChoice {
        std::string identifier;
        std::string prefab;                         // project-relative
        // "call" (the call's or dialog's map), "meta" (the source's .meta), "project" (a prefab named
        // like it), "generated"
        std::string from;
        std::string script;                         // generated: its script, Lua-directory relative
        bool scriptExists = false;                  // that script is the project's already: used, not written
        int objects = 0;
        std::vector<std::string> fields;            // the fields the file sets on them (R75)
    };

    // R82: what an import makes, per kind, and what it does not import with the reason
    struct MapImportReport {
        struct Level {
            std::string name;
            std::string world;                      // its Level World; "" alone
            double x = 0.0, y = 0.0;                // bottom-left corner, world units
            double width = 0.0, height = 0.0;
            int depth = 0;
            std::vector<std::pair<std::string, std::string>> layers;   // name, kind (tiles, values, rules, objects)
            int objects = 0;
        };
        struct World {
            std::string name;
            std::string layout;                     // free, grid, horizontal, vertical
            int levels = 0;
        };
        struct RuleAsset {
            std::string name;
            std::string file;                       // assets-relative
            int values = 0;
            int ruleLayers = 0;
            std::vector<std::string> inexactLayers; // rules import: art that can differ from the file's (R71)
            std::vector<std::string> notes;
        };
        struct File {
            std::string kind;                       // "script", "enum", "level_script", "prefab"
            std::string path;                       // project-relative
            std::string action;                     // "write", "keep" (the project's: used, never written), "rewrite"
        };
        std::string format;                         // "ldtk", "tiled"
        std::string root;                           // what carries the Map Import component
        std::vector<World> worlds;
        std::vector<Level> levels;
        std::vector<ImportReport::Grid> grids;      // Tiled: S50's Grid
        std::vector<ImportReport::Tileset> tilesets;
        std::vector<RuleAsset> ruleAssets;
        std::vector<PrefabChoice> prefabs;
        std::vector<File> files;
        std::vector<ImportNote> notImported;
        std::vector<std::string> warnings;
        int64_t tiles = 0;                          // cells holding a tile
        int64_t values = 0;                         // cells holding a value
        int64_t bakedTiles = 0;
        int objects = 0;
    };

    struct MapImportResult {
        bool ok = false;
        ImportProblem problem;                      // kinds: invalid_value, unknown_prefab, import_failed, grid_not_found, parse
        Entity root = NULL_ENTITY;                  // what carries the Map Import component (none after a prefab import)
        std::vector<Entity> levels;
        std::vector<Entity> layers;
        std::vector<Entity> objects;
        std::vector<Entity> removed;                // a re-import: the GameObjects gone from the file
        std::vector<std::string> files;             // project-relative: what the step wrote
        std::vector<std::string> levelPrefabs;      // LevelsAs::Prefabs, project-relative
        std::string prefab;                         // options.prefab, project-relative
        MapImportReport report;
        bool changed = false;                       // a re-import: false when nothing differed (no undo step)
    };

    // R82: what applyMapImport would make; reads the disk, writes nothing. `problem` receives why it
    // cannot be imported (an unknown prefab of the mapping); the report is then empty
    MapImportReport previewMapImport(const ImportPlan& plan, const MapImportOptions& options, ImportProblem* problem = nullptr);
    // R68 to R79, D12: the plan as one undo step; on any failure it is rolled back
    MapImportResult applyMapImport(const ImportPlan& plan, const MapImportOptions& options);
    // R80: reads the root's source again (by its GUID first) and rewrites what the file owns, as
    // one undo step (none when nothing changed); a failure changes nothing
    MapImportResult reimportMapImport(Project* project, uint32_t sceneId, Entity root);
    // R81: an earlier import's Grid converted to this mapping in one undo step ("Upgrade Import")
    MapImportResult upgradeImport(Project* project, uint32_t sceneId, Entity grid);

    // the Map Import root of `entity`: itself or its nearest ancestor with the component
    Entity mapImportRootOf(Scene* scene, Entity entity);
    // R141: a Grid with S50's importSource and no Map Import component above it
    bool isEarlierImport(Scene* scene, Entity grid);
    // R30, R80: the cells of layers under `entity` are the file's (an S50 linked Grid, or a linked
    // Map Import above)
    bool linkedCells(Scene* scene, Entity entity);
    // R80: the property is the file's while the import is linked: a Level's position and size, an
    // object's position and scale, a script property named by the file's fields (from the mapping
    // in the source's .meta, D12). The Inspector shows it read-only, MCP refuses it (locked_linked)
    bool fileOwned(Project* project, SceneProject* sceneProject, Entity entity, ComponentType component, const std::string& property);
    // the error text of such a write
    std::string lockedLinkedMessage(const std::string& property);

    // the hot-reload hook's half for Map Import roots (TilemapImportApply.h linkedSourcesChanged)
    void mapImportSourcesChanged(Project& project, const std::vector<std::filesystem::path>& changed);
    // R80: a scene just opened re-imports its linked maps (one changed while it was closed)
    void reimportLinkedOnOpen(Project& project, uint32_t sceneId);
    // §9: a copy of an import root is no import: its Map Import component goes, with a Console line
    void unlinkCopies(Scene* scene, const std::vector<Entity>& copies);

    // R143: the `import:` section of a map file's .meta: the last import's options and R74's mapping
    struct MapImportMeta {
        bool found = false;
        bool linked = false;
        LevelsAs levels = LevelsAs::Scene;
        MapAutoLayers autoLayers = MapAutoLayers::Baked;
        std::string level;
        std::string tilesetsDir;                    // project-relative, "" next to the map
        std::map<std::string, std::string> prefabs; // identifier -> project-relative .prefab
        std::map<std::string, std::vector<std::string>> fields;   // identifier -> the fields the file sets
        std::vector<std::string> levelFields;       // the level script's file-owned properties
    };
    MapImportMeta readImportMeta(Project* project, const std::filesystem::path& mapFile);

}

#endif // TILEMAP_LEVEL_IMPORT_APPLY_H
