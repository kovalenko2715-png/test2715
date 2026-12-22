// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The import dialog of a dropped .tmj, .tmx or .ldtk (docs/specs/S106-level-design.md R117, R82):
// Linked, Levels (all or one), Levels as Prefabs, Auto-layers, the object mapping table (R74), the
// tilesets folder, and the report of what the import makes and what it leaves out. Drawn through
// EditorModal, so an agent sees its fields in editor_status and answers it with respond_dialog
// (fields linked, level, levels_as_prefabs, auto_layers, tilesets_dir, prefab.<Identifier>).

#ifndef TILEMAP_MAP_IMPORT_DIALOG_H
#define TILEMAP_MAP_IMPORT_DIALOG_H

#include "tilemap/import/LevelImportApply.h"

#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::tilemapimport {

    class MapImportDialog {
    public:
        static MapImportDialog& get();

        // a dropped map (absolute or project path); the dialog opens on the next frame
        void open(Project* project, uint32_t sceneId, const std::string& mapFile, Entity parent);
        // every frame (App)
        void show();

    private:
        Project* project = nullptr;
        uint32_t sceneId = 0;
        Entity parent = NULL_ENTITY;
        std::string file;
        bool opening = false;
        bool loaded = false;
        std::string loadError;
        ImportPlan plan;

        // the options as the dialog shows them
        bool linked = false;
        int level = 0;                          // 0: all levels, else levelNames[level - 1]
        bool levelsAsPrefabs = false;
        int autoLayers = 0;                     // 0 Baked, 1 Rules
        char tilesetsDir[512] = {};             // project-relative; "" next to the map
        std::vector<std::string> levelNames;
        // R74's table: an identifier and the prefab the user chose ("": the next steps decide)
        struct MappingRow {
            std::string identifier;
            char prefab[512] = {};
        };
        std::vector<MappingRow> mapping;

        MapImportReport report;
        ImportProblem problem;
        std::string optionsKey;                 // the options the report was made for

        MapImportOptions options() const;
        void refresh();
        void drawReport();
    };

}

#endif // TILEMAP_MAP_IMPORT_DIALOG_H
