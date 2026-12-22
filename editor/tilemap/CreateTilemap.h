// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// "Create Tilemap" (docs/specs/S106-level-design.md R94): a tile sheet or a .tileset dropped on the
// Scene view or the Hierarchy opens it with the tile size prefilled; Create makes the tileset when
// the sheet has none, a Grid with one layer painting with it, opens the Tile Palette and arms Paint,
// all one undo step. Also the tileset a Grid's first layer starts with (R102), and the choice of one
// when the project has several.
//
// The dialog is built to grow: a new source kind is a TilemapSourceKind with its prefill in open() and
// its step in createTilemap(); a new row of options is drawn in showCreate() after drawTileSize() and
// carried in CreateTilemapRequest to createTilemap().
//
// Tile Rules (S106 R94): for a texture or a tileset the dialog offers a Tile Rules template (None, or a
// template of TileRuleTemplates.h with its origin tile). With one chosen, Create also writes
// "<tileset name>.tilerules" beside the tileset (newTileRules' one value "Solid", collision solid, its
// rule layer's group "Ground" made by the template) and makes the tilemap from it: a Grid, a Values
// layer, a Rule layer per rule layer and the Values collider (RuleTilemapCreate.h); a dropped .tilerules
// makes the same from that asset. The Tile Palette then opens on the Values layer with Paint armed and
// the first colliding value chosen.

#pragma once

#include "ecs/Entity.h"

#include <cstdint>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::tilemap {

    enum class TilemapSourceKind { Texture, Tileset, TileRules };

    // the template list of the dialog: "None", then the templates by their names (blob_47, ...)
    const std::vector<std::string>& ruleTemplateChoices();

    struct CreateTilemapRequest {
        TilemapSourceKind kind = TilemapSourceKind::Texture;
        std::string source;              // assets-relative
        int tileWidth = 16;              // pixels: the slicing of a texture, the Grid's cell
        int tileHeight = 16;
        Entity parent = NULL_ENTITY;     // the Grid's parent
        // S106 R94: an index into ruleTemplateChoices() (0: None) and the block's top-left tile id
        int ruleTemplate = 0;
        int originTile = 0;
    };

    struct CreateTilemapResult {
        Entity grid = NULL_ENTITY;
        Entity layer = NULL_ENTITY;
        std::string tileset;             // assets-relative
        bool tilesetWritten = false;     // made or re-sliced in the step
        // S106 R94: a tilemap made from Tile Rules (`layer` is then its Values layer)
        std::string tileRules;           // assets-relative; empty: a plain tile layer
        bool tileRulesWritten = false;
        std::vector<Entity> ruleLayers;
        bool collider = false;
        int firstValue = 0;              // the value the brush starts with
    };

    // the whole creation as one undo step "Create Tilemap" in the scene's history; false, nothing
    // left behind, and why
    bool createTilemap(Project* project, uint32_t sceneId, const CreateTilemapRequest& request, CreateTilemapResult& result, std::string& error);

    // where a template's new .tilerules goes: "<tileset name>.tilerules" beside the tileset, "<name> 2"
    // and on when taken (assets-relative)
    std::string newTileRulesPathFor(Project& project, const std::string& tileset);

    // ---- the prefilled tile size
    struct TileSizeGuess {
        int width = 16;
        int height = 16;
        const char* from = "default";    // "sprite_mode", "file_name", "default", "image"
    };
    // the texture's Sprite Mode grid cell, else its name@WxH cell, else 16 when it divides both
    // sides, else the largest size that does (their greatest common divisor). 0: not given.
    TileSizeGuess guessTileSize(int imageWidth, int imageHeight, int gridCellWidth, int gridCellHeight, int nameCellWidth, int nameCellHeight);

    // a texture the Scene view takes as a tile sheet (a Sprite otherwise): a Grid Sprite Mode, a
    // name@WxH name, or a .tileset made from it beside it
    bool isTileSheet(Project& project, const std::string& texturePath);

    // ---- R102: the tileset of a Grid's first layer
    // the project's .tileset files, assets-relative, sorted
    std::vector<std::string> projectTilesets(Project& project);

    class CreateTilemapDialog {
    public:
        static CreateTilemapDialog& get();

        // a dropped texture or .tileset (assets-relative); the dialog opens on the next frame
        void open(Project* project, uint32_t sceneId, const std::string& source, Entity parent);
        // a new first layer and several tilesets: which one it paints with
        void chooseTileset(Project* project, uint32_t sceneId, Entity layer, std::vector<std::string> tilesets);

        // every frame; true on the frame a tilemap was created (the App opens the Tile Palette)
        bool show();

    private:
        Project* project = nullptr;
        uint32_t sceneId = 0;
        bool opening = false;
        CreateTilemapRequest request;
        int imageWidth = 0, imageHeight = 0;
        // the slicing of the .tileset the sheet already has (0: none)
        int existingWidth = 0, existingHeight = 0;
        std::string sizeFrom;
        std::string error;
        // a dropped .tilerules: its values and rule layers, shown
        std::string rulesSummary;

        bool choosingOpen = false;
        uint32_t chooseScene = 0;
        Entity chooseLayer = NULL_ENTITY;
        std::vector<std::string> chooseList;
        int chooseIndex = 0;

        void drawSource();
        void drawTileSize();
        bool showCreate();
        void showChoose();
    };

}
