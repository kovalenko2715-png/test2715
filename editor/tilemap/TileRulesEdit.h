// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// Tile Rules documents as the editor makes and changes them (docs/specs/S106-level-design.md R107,
// R108, R117, R122, R139): the colour a new value takes, a new asset, its undoable file write, the
// use counts a delete reports, and the preview image edit_tile_rules returns. The Tile Rules window
// shares them.
//
// Writes go through ProjectFileWrites::writeUndoable (a WriteFilesCmd on the project history,
// AtomicFile underneath: one undo step); TileRulesPool takes the written document, and drops its
// copy after the step's undo and redo so the next reader loads the file; after the write, its undo
// and its redo the open scenes' Rule layers reading the asset re-solve (refreshTileRules, R106).

#pragma once

#include "command/type/WriteFilesCmd.h"
#include "pixelart/PixelImage.h"
#include "tilemap/TileCells.h"
#include "tilemap/TileRules.h"
#include "tilemap/TilesetEdit.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace jasperengine {
    class Scene;
}

namespace jasperengine::editor {
    class Project;
}

namespace jasperengine::editor::tilemap {

    // ---- R108 colours
    // levels::leastUsedColor's palette (the one Levels take colours from) as "#rrggbb": the colour
    // fewest of `used` ("#rrggbb", any case) have, the earliest on a tie
    std::string leastUsedColor(const std::vector<std::string>& used);
    // the colour of a new value of `data`: the least used among its values' colours
    std::string newValueColor(const TileRulesData& data);

    // ---- R117 new assets
    // A new document: one value "Solid" (collision solid, the palette's first colour) and one rule
    // layer "Main" drawing with `tileset` (an empty reference: none yet), no rules
    TileRulesData newTileRules(const std::string& name, const AssetRef& tileset);
    // a WriteFilesCmd item with the document's bytes (tilerules::write), the rule layers' tileset
    // GUIDs stamped from the asset database
    WriteFilesCmd::Item tileRulesFileItem(Project* project, const std::filesystem::path& absolute, const TileRulesData& data);
    // the document as one undo step on the project history (see above); false with the reason
    bool writeTileRulesFile(Project* project, const std::filesystem::path& absolute, const TileRulesData& data, std::string& error,
                            const std::string& stepName = {});
    // "Create Tile Rules": a new asset in `directory`, "New Tile Rules.tilerules", or, for a tileset
    // file, "<tileset name>.tilerules" with its rule layer drawing with it ("<name> 2" and on when
    // taken); the path written, empty with `error`
    std::filesystem::path createTileRulesAsset(Project* project, const std::filesystem::path& directory, const std::filesystem::path& tilesetFile,
                                               std::string& error);

    // ---- R107 what a delete takes with it
    struct TileRulesUse {
        enum class Kind : uint8_t { Value, Group, RuleLayer };
        Kind kind = Kind::Value;
        int value = 0;                   // Value: its number
        std::string layer;               // Group, RuleLayer: the rule layer's name
        std::string group;               // Group: its name
    };
    struct TileRulesUseCount {
        size_t rules = 0;                // rules of the asset that go with it
        uint64_t cells = 0;              // cells of open scenes that use it
        bool inUse() const { return rules > 0 || cells > 0; }
    };
    // The rules a delete removes: a value's rules are those whose pattern or `outside` names it, or
    // name a group only it belongs to; a group's and a rule layer's are the rules they hold
    size_t rulesUsing(const TileRulesData& data, const TileRulesUse& use);
    // The cells of one scene that use it (`assetPath` as TileRulesPool::pathOf names the layers'
    // asset): a value, the cells of this asset's Values layers holding it; a rule layer, the cells
    // where its Rule layers drew a generated tile; a group, the cells holding a generated tile one of
    // its rules made (by the entries' order, counted with each layer's Enabled Groups, `data` the
    // asset as solved)
    uint64_t sceneCellsUsing(Scene* scene, const std::string& assetPath, const TileRulesData& data, const TileRulesUse& use);
    // the same over every open scene and prefab stage, with the asset as TileRulesPool holds it
    uint64_t openSceneCellsUsing(Project* project, const std::string& assetPath, const TileRulesUse& use);
    TileRulesUseCount tileRulesUseCount(Project* project, const std::string& assetPath, const TileRulesData& data, const TileRulesUse& use);
    // Deletes it and what rulesUsing counts (a layer `outside` naming a deleted value falls back to
    // extend); the value's number and the rules' ids stay retired. False when it does not exist.
    bool removeTileRulesItem(TileRulesData& data, const TileRulesUse& use);

    // ---- R122 the preview
    // The built-in sample (16 x 10 cells, origin (0, 0)): a block with a hole (edges, outer and inner
    // corners), one-wide runs both ways, a 2 x 2 block and single cells, in `value`; the rest holds
    // `outer`, or stays empty when it is 0
    TileCells tileRulesSampleValues(int value, int outer);
    CellRect tileRulesSampleRegion();
    // A CPU composite of rule layer `layer` solved over `values` in `region` (seed 0, every optional
    // group enabled), each cell over its value's colour, drawn as a rectangle grid of the tileset's
    // tile size, tiles bottom to top in reverse rule order with their offsets and alpha; scaled 2x
    // for tiles of 16 pixels or less. Deterministic: the same inputs give the same bytes. False when
    // the layer cannot be solved (unknown layer); `missing` counts entries whose tile has no image.
    bool tileRulesPreviewImage(const TileRulesData& data, int layer, const TilesetRuntime& tileset, const TileCells& values, const CellRect& region,
                               TilesetPagePixels& pages, PixelImage& out, size_t& missing);

}
