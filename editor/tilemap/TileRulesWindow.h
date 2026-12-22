// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The Tile Rules window (docs/specs/S106-level-design.md R105 to R110): double-click a .tilerules,
// Window > 2D > Tile Rules, or "Edit Rules" with a rule layer (editRules). On the left the value
// table, the rule layers and the groups and rules of the selected rule layer (a reorderable list
// with enable toggles and a thumbnail of each rule); on the right the selected rule's editor (the
// pattern grid and its palette, the tile picker for alternatives and stamps, the filters and the
// output) or the selected group's, the preview of the built-in sample solved with the asset and,
// when a caller gives one, a coverage panel. A validation strip under the toolbar lists the asset's
// problems; a click selects the offending rule.
//
// Every edit is one undo step on the project history through writeTileRulesFile (R106, D11: a
// WriteFilesCmd; a field held across frames writes once when let go); the window re-reads the file
// when it changes on disk or the history undoes a write. Deleting a used value, group or rule layer
// asks in an EditorModal with its counts (R107); an unused one goes at once.

#pragma once

#include "tilemap/TileRuleSolver.h"
#include "tilemap/TileRulesWindowLogic.h"
#include "tilemap/TilesetPool.h"
#include "texture/Texture.h"

#include "imgui.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace jasperengine::editor {
    class Project;
    class CommandCatalog;
}

namespace jasperengine::editor::tilemap {

    // R110: the rule the window has selected, for the Scene view's outline of its cells
    struct TileRulesSelection {
        std::string assetPath;           // Assets-relative; empty: no asset open
        std::string ruleLayer;           // the selected rule layer's name
        int ruleId = -1;                 // -1: no rule selected
        bool hasRule() const { return !assetPath.empty() && ruleId >= 0; }
    };

    // R110: what the coverage panel lists (R27's cells of one Rule layer) and how a click frames a cell
    struct TileRulesCoverageView {
        std::string title;               // the Rule layer it describes ("Walls (Cave 1)")
        tilerules::Coverage coverage;
        std::function<void(const CellCoord&)> frameCell;
    };

    class TileRulesWindow {
    public:
        static constexpr const char* WINDOW_NAME = "Tile Rules";

        explicit TileRulesWindow(Project* project);

        void show();
        void setOpen(bool open);
        bool isOpen() const { return windowOpen; }
        // opens the .tilerules (absolute or Assets-relative)
        void open(const std::filesystem::path& file);
        // "Edit Rules" (R105): opens the asset with the rule layer named `ruleLayer` selected
        void editRules(const std::filesystem::path& file, const std::string& ruleLayer);
        void resetForProjectSwitch();
        // the copy, paste, duplicate and delete keys of the catalog (S25)
        void bindCommands(CommandCatalog& catalog);
        // the window has the keyboard (its shortcut context)
        bool takesKeys() const;

        // R110: the selected rule, for the Scene view
        TileRulesSelection selectedRule() const;
        // R110: selects a rule of the open asset (the Scene view's Alt+click on a generated tile)
        void selectRule(int ruleId);
        // R110: shows the coverage panel with `view` until cleared or replaced
        void showCoverage(TileRulesCoverageView view);
        void clearCoverage();

    private:
        Project* project;
        bool windowOpen = false;
        bool focusRequested = false;
        bool focused = false;

        // ---- the document
        std::filesystem::path file;                  // absolute; empty: none
        std::string assetPath;                       // the pool's key (Assets-relative)
        TileRulesData document;
        std::string documentText;                    // the file's bytes as last read or written
        uint64_t documentGeneration = 0;             // moves on with every change of `document`
        bool loaded = false;
        std::string loadError;
        double lastDiskCheck = -1.0;
        uint64_t poolRevision = 0;
        std::string notice;
        bool noticeIsError = false;
        std::vector<TilesetProblem> problems;        // tilerules::validate of the document
        // an edit's result, shown from the next frame: the lists drawing this frame hold references
        // into `document`
        struct PendingDocument {
            TileRulesData data;
            std::string text;
        };
        std::unique_ptr<PendingDocument> pending;

        // ---- the selection
        int selectedLayer = 0;
        int selectedGroup = -1;
        int selectedRuleId = -1;
        int layerAfterEdit = -1;                     // a rule layer an edit made: selected with its document
        ruleswindow::PaletteChoice paletteChoice;

        // ---- the field being held (a drag, a slider, typing), as the Tileset Editor's: the fields
        // read the document every frame, so the one held shows this copy until it is let go
        struct HeldField {
            ImGuiID id = 0;
            int frame = -1;
            double values[4] = {0.0, 0.0, 0.0, 0.0};
            int ruleId = -1;                         // the rule it edits when it was taken
        };
        HeldField held;

        // ---- the tile picker
        bool stampMode = false;
        bool stampDragging = false;
        int stampSource = -1;
        int stampCol0 = 0, stampRow0 = 0, stampCol1 = 0, stampRow1 = 0;
        int32_t pickedTile = NO_TILE;                // the last tile clicked (the template origin)

        // ---- forms
        char layerTilesetPath[260] = {0};
        int layerTilesetFor = -1;

        // ---- the modals
        TileRulesUse pendingUse;
        std::string pendingMessage;
        bool deleteOpenRequested = false;

        bool templateOpenRequested = false;
        int templateKind = 3;
        int templateOrigin = 0;
        int templateValue = 0;
        int templateOuter = 0;
        char templateGroup[64] = "Ground";
        std::string templateError;

        bool terrainOpenRequested = false;
        int terrainSet = 0;
        std::vector<int> terrainValues;              // per terrain: an index into the value choices (0: a new value)
        char terrainGroup[64] = "Terrain";
        std::string terrainError;

        bool remapOpenRequested = false;
        bool remapWholeLayer = false;
        char remapName[64] = "Copy";
        int remapShiftX = 0, remapShiftY = 0;
        std::vector<int> remapValues;                // per value of the table: an index into the table
        std::string remapError;

        // the salts a dialog's preview drew with, replayed by its write so the written rules are
        // the ones shown; new ones come from tilerules::randomSalt
        std::vector<uint32_t> dialogSalts;
        SaltSource dialogSaltSource();

        // ---- previews: CPU images uploaded as textures; a replaced texture is destroyed a frame later
        struct PreviewImage {
            Texture texture;
            int width = 0, height = 0;
            std::string key;                         // what it shows; a new key re-renders it
            std::string note;
        };
        PreviewImage preview;
        PreviewImage dialogPreview;
        std::vector<Texture> retired;
        uint64_t uploads = 0;

        // ---- R110
        bool hasCoverage = false;
        TileRulesCoverageView coverage;

        void reload();
        void pollDisk();
        void setDocument(TileRulesData data, std::string text);
        void applyPending();
        // the newest document: an edit's result not shown yet, else the one shown
        const TileRulesData& latest() const { return pending ? pending->data : document; }
        // one undo step: applies `change` to a copy of the document and writes it, unless the edit
        // adds a problem that makes the document wrong to write (said in the notice line)
        bool edit(const std::string& name, const std::function<void(TileRulesData&)>& change);
        bool editRule(const std::string& name, int ruleId, const std::function<void(TileRule&)>& change);
        void setNotice(const std::string& text, bool error);
        void clampSelection();

        // the selected rule layer's tileset (null without one)
        std::shared_ptr<const TilesetRuntime> layerTileset(int layer) const;
        const TileRule* selectedRulePtr() const;
        // the selected group when the document drawn has it, else -1
        int shownGroup() const;

        template <typename T>
        bool heldField(const char* label, T* values, int count, const std::function<void()>& draw);
        bool heldColor(const char* id, float* values, const char* label, float width);

        // deletes, asking first when it is in use (R107)
        void requestDelete(const TileRulesUse& use);
        void deleteNow(const TileRulesUse& use);
        void copySelection();
        void pasteClipboard();
        void duplicateSelection();
        void deleteSelection();

        void drawToolbar();
        void drawProblems();
        void drawValues();
        void drawLayers();
        void drawRuleList();
        void drawRuleRow(int group, size_t index, const TileRule& rule, const TilesetRuntime* tileset);
        void drawGroupEditor();
        void drawRuleEditor(const TileRule& rule);
        void drawPatternGrid(const TileRule& rule);
        void drawPalette();
        void drawTilePicker(const TileRule& rule);
        void drawRuleFilters(const TileRule& rule);
        void drawPreview();
        void drawCoverage();
        void drawDeleteModal();
        void drawTemplateModal();
        void drawTerrainModal();
        void drawRemapModal();
        // re-renders `image` from `data` when `key` changed; draws it scaled to `maxWidth`
        void drawPreviewImage(PreviewImage& image, const TileRulesData& data, int layer, int value, int outer, const std::string& key, float maxWidth);
        void uploadPreview(PreviewImage& image, const PixelImage& pixels);
    };

}
