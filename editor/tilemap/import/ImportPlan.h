// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// What a tile map importer found (docs/specs/S50-grid-tilemap.md R44-R48, D11): the pure result of
// parsing a map file, with nothing written and no engine state touched. Apply turns it into
// .tileset files and GameObjects; the preview (R46) reports its counts.
//
// Cells are in the engine's space: y up, row 0 the bottom row, so a layer's anchors from
// tilegrid::cellToLocal land on the source map's drawn positions (up to one translation per map).
// Values are D3's: tile id + 1 and the flip bits, terrain 0 for none.

#ifndef TILEMAP_IMPORT_PLAN_H
#define TILEMAP_IMPORT_PLAN_H

#include "tilemap/TileGridLayout.h"
#include "tilemap/TileTypes.h"
#include "tilemap/Tileset.h"

#include "json.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace jasperengine::editor::tilemapimport {

    // Reads a file next to the map, by a path relative to the map's directory; false when it
    // cannot be read. The caller decides what a map may reach (it holds the project's root)
    using FileReader = std::function<bool(const std::string& path, std::string& out)>;

    // Why a parse failed. Typed as the MCP errors (R79): kind "parse" carries a JSON path in
    // `field` or a line number in `line` (with the `field` "line N"), kind "tileset_missing" names
    // the external file it could not read
    struct ImportProblem {
        std::string kind = "parse";
        std::string field;
        std::string message;
        std::string fix;
        std::string file;
        int line = 0;
    };

    struct ImportCell {
        int32_t x = 0;
        int32_t y = 0;
        uint32_t value = 0;        // D3's cell value; 0: no tile (a terrain-only cell)
        uint8_t terrain = 0;       // D3's terrain plane value: 0 none, else global terrain index + 1
        bool operator==(const ImportCell& o) const { return x == o.x && y == o.y && value == o.value && terrain == o.terrain; }
    };

    struct ImportLayer {
        std::string name;          // "Group/Layer"
        // Tiled's layer id ("<id>#<tileset>" for the cells of a further tileset); "" for LDtk's
        // and when the file has none. S106's linked re-import matches layers by it (R80)
        std::string sourceId;
        int tileset = -1;          // index in ImportPlan::tilesets; -1: an empty layer of no tileset
        std::vector<ImportCell> cells;   // sorted by (y, x)
        bool visible = true;
        float opacity = 1.0f;
        double offsetX = 0.0;      // pixels, y up
        double offsetY = 0.0;
        int chunks = 0;            // the source file's chunks (infinite maps); 0 when finite
    };

    // A Grid and its layers, back to front
    struct ImportGrid {
        std::string name;
        TileGridSpec spec;
        double originX = 0.0;      // where the Grid sits, pixels, y up (LDtk's world position)
        double originY = 0.0;
        std::vector<ImportLayer> layers;
    };

    struct ImportImage {
        int source = 0;            // TilesetSource::id
        std::string path;          // relative to the map's directory, normalized
        int width = 0;             // from the file; 0 when it does not say
        int height = 0;
    };

    struct ImportTileset {
        TilesetData data;          // sources' assets hold the images' paths (ImportImage::path)
        std::string externalFile;  // the .tsj/.tsx it came from, relative to the map's directory; "" when embedded
        std::vector<ImportImage> images;
        int64_t sourceUid = -1;    // LDtk's tileset uid; -1 for Tiled's and for generated tilesets
        // LDtk's own record of the fully opaque tiles (cachedPixelData), ascending; empty when the
        // file has none. A solver comparing against LDtk's baked tiles needs LDtk's opacity (S106 R22)
        std::vector<int32_t> opaqueTiles;
    };

    // What the map holds and the importer does not make (R46)
    struct ImportSkipped {
        std::string kind;          // "object_layer", "image_layer", "parallax", "entities", "hex_rotation", "tint", "collision", "wang_set"
        std::string name;          // the layer, level or tile it is on
        int count = 1;
    };

    // The counts of the R46 report
    struct ImportCounts {
        int grids = 0;
        int layers = 0;
        int tilesets = 0;
        int images = 0;
        int64_t tiles = 0;         // cells holding a tile
        int64_t terrainCells = 0;  // cells holding a terrain
        int skipped = 0;
        int warnings = 0;
    };

    // ---- The level-design view (docs/specs/S106-level-design.md R67 to R82)
    //
    // The parsers fill two views of one file. `grids` and `skipped` above are S50's mapping (IntGrid
    // as a generated terrain set, stacks as overlay layers, entities skipped), which the S50 apply
    // and the re-import of earlier imports (R81) keep consuming unchanged. The fields below are
    // S106's mapping of the same file: Levels and Level Worlds, Values layers with their original
    // numbers, Tile Rules documents, baked tiles with offsets and alpha, objects with typed fields,
    // entity definitions, enums, and a report of everything this view does not import.
    //
    // Units are pixels, y up. A level's layers share one origin: the level's top-left corner plus
    // the layer's own offset; cell (x, y) of a layer covers [x*g, (x+1)*g] x [y*g, (y+1)*g] there, so
    // LDtk's row r is y = -1 - r. Anchoring at the top keeps a rule's `every` offsets independent of
    // the level's height, as they are in LDtk, whose rows count down from the top.

    enum class ImportFieldType { Int, Float, Bool, String, Multilines, Color, Enum, FilePath, Point, EntityRef };

    // One value of a field (R75)
    struct ImportFieldValue {
        bool null = false;         // LDtk's null (a field that can be null), Tiled's object reference 0
        int64_t i = 0;             // Int
        double f = 0.0;            // Float
        bool b = false;            // Bool
        // String, Multilines, FilePath; Enum: the value's name; Color: "#rrggbb"; EntityRef: the
        // target's source id (LDtk iid, Tiled object id)
        std::string s;
        // Point: pixels, y up, relative to the owner's position (R46): an object's pivot, a level's
        // bottom-left corner (its GameObject's position)
        double x = 0.0;
        double y = 0.0;
    };

    struct ImportField {
        std::string name;
        ImportFieldType type = ImportFieldType::String;
        std::string enumName;      // Enum: the ImportEnum's name
        bool isArray = false;
        std::vector<ImportFieldValue> values;   // exactly one unless isArray
    };

    // A field's declaration: what a generated script's property says (R74)
    struct ImportFieldDef {
        std::string name;
        ImportFieldType type = ImportFieldType::String;
        std::string enumName;
        bool isArray = false;
        bool canBeNull = true;     // false on a reference: the property is `required` (R43)
        bool hasMin = false;
        bool hasMax = false;
        double min = 0.0;
        double max = 0.0;
        bool hasDefault = false;
        ImportFieldValue defaultValue;
        int arrayMin = -1;         // -1: no limit
        int arrayMax = -1;
        // R45's hint from LDtk's display mode: "" none, "radius", "points", "path", "loop", "link",
        // "label" or "tint"
        std::string gizmo;
        std::string gizmoUnit;     // "cells" for a radius in grid cells; "" for pixels
        std::string color;         // "#rrggbb", "" none
        std::string tooltip;       // the field's documentation
        bool autoChain = false;    // LDtk's autoChainRef: the placement block's `chain` (R49)
    };

    // A rectangle of a tileset image (LDtk's TilesetRect), pixels, y down as images are
    struct ImportTileRect {
        int64_t sourceTileset = -1;   // LDtk's tileset uid
        int tileset = -1;             // the plan's tileset when it has one, else -1
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;
    };

    struct ImportEntityDef {
        std::string identifier;
        int64_t uid = 0;
        std::string color;         // "#rrggbb"
        int width = 0;             // pixels
        int height = 0;
        bool resizableX = false;
        bool resizableY = false;
        bool keepAspectRatio = false;
        double pivotX = 0.0;       // 0 to 1, y up (LDtk's pivotY 0 is the top: 1 here)
        double pivotY = 0.0;
        bool hasTile = false;
        ImportTileRect tile;
        int maxCount = 0;          // 0: no limit
        std::string limitScope;    // "layer", "level" or "world"
        std::string limitBehavior; // "move_last", "discard_old" or "prevent"
        std::vector<std::string> tags;
        std::string doc;
        std::vector<ImportFieldDef> fields;
    };

    struct ImportEnumValue {
        std::string name;
        std::string color;         // "#rrggbb"
    };

    struct ImportEnum {
        std::string name;
        int64_t uid = 0;
        std::string externalFile;  // LDtk's external enum source, "" for a project enum
        std::vector<ImportEnumValue> values;
    };

    // An object to place as a prefab instance (R73, R79)
    struct ImportObject {
        std::string identifier;    // LDtk's entity identifier; Tiled's class (or type)
        std::string sourceId;      // LDtk's iid; Tiled's object id
        std::string name;          // Tiled's name; LDtk's identifier
        double x = 0.0;            // the pivot, in its layer's space (pixels, y up)
        double y = 0.0;
        double width = 0.0;
        double height = 0.0;
        double pivotX = 0.0;       // where (x, y) is in the box, 0 to 1, y up
        double pivotY = 0.0;
        double rotation = 0.0;     // degrees, counter-clockwise
        bool resizableX = false;
        bool resizableY = false;
        std::string color;         // "#rrggbb", "" none
        bool hasTile = false;
        ImportTileRect tile;       // LDtk's display tile
        uint32_t tileValue = 0;    // Tiled's tile object: D3's cell value in `tileTileset`; 0 none
        int tileTileset = -1;
        std::vector<std::string> tags;
        std::vector<ImportField> fields;
    };

    // A tile drawn outside a cell's single slot (R35, R40, R72)
    struct ImportBakedTile {
        int32_t x = 0;             // the anchor cell
        int32_t y = 0;
        uint32_t value = 0;        // D3's cell value: tile id + 1 and the flip bits
        int32_t offsetX = 0;       // pixels from the anchor cell's place, y up
        int32_t offsetY = 0;
        uint8_t alpha = 255;
        bool operator==(const ImportBakedTile& o) const {
            return x == o.x && y == o.y && value == o.value && offsetX == o.offsetX && offsetY == o.offsetY && alpha == o.alpha;
        }
    };

    struct ImportValueCell {
        int32_t x = 0;
        int32_t y = 0;
        uint8_t value = 0;         // the source's own number, 1 to 254 (R70)
    };

    enum class ImportLayerKind {
        Tiles,     // cells, and baked tiles for the rest of each stack
        Values,    // a Values layer (R2) of `ruleAsset`'s table
        Rules,     // an auto-layer: its baked tiles, and the rule layer that makes them (R71)
        Objects,   // an Object Layer (R48)
    };

    struct ImportLevelLayer {
        ImportLayerKind kind = ImportLayerKind::Tiles;
        std::string name;
        std::string sourceId;      // LDtk's layer iid (":rules" appended for an IntGrid layer's art); Tiled's layer id
        int gridSize = 16;         // pixels per cell
        int width = 0;             // cells; 0 when unbounded (Tiled)
        int height = 0;
        double offsetX = 0.0;      // pixels, y up
        double offsetY = 0.0;
        bool visible = true;
        float opacity = 1.0f;
        int tileset = -1;          // Tiles, Rules: index in ImportPlan::tilesets
        std::vector<ImportCell> cells;           // Tiles: sorted by (y, x); terrain unused
        std::vector<ImportBakedTile> baked;      // Tiles, Rules: in draw order, the bottom first
        std::vector<ImportValueCell> values;     // Values: sorted by (y, x)
        int ruleAsset = -1;        // Values, Rules: index in ImportPlan::ruleAssets
        std::string ruleLayer;     // Rules: the rule layer's name in that asset ("" when it has none)
        int valueSource = -1;      // Rules: the index, in the same level, of the Values layer it reads
        std::vector<std::string> enabledGroups;  // Rules: the optional groups this layer turns on (R24)
        uint32_t seed = 0;         // Rules: the layer seed (R19)
        std::vector<ImportObject> objects;       // Objects, in the source's order
    };

    struct ImportLevelBackground {
        std::string color;         // "#rrggbb"
        std::string image;         // relative to the map's directory, normalized; "" none
        std::string mode;          // "unscaled", "contain", "cover", "cover_dirty" or "repeat"
        double pivotX = 0.0;       // 0 to 1, y up
        double pivotY = 0.0;
        double x = 0.0;            // the shown part's top-left corner, in the level's layer space
        double y = 0.0;
        double scaleX = 1.0;
        double scaleY = 1.0;
        double cropX = 0.0;        // the shown part of the image, image pixels, y down
        double cropY = 0.0;
        double cropWidth = 0.0;
        double cropHeight = 0.0;
    };

    struct ImportLevel {
        std::string name;
        std::string sourceId;      // LDtk's iid
        int world = 0;             // index in ImportPlan::worlds
        double x = 0.0;            // the rectangle: bottom-left corner, pixels, y up (R69)
        double y = 0.0;
        double width = 0.0;
        double height = 0.0;
        int depth = 0;             // LDtk's worldDepth
        ImportLevelBackground background;
        std::vector<ImportField> fields;
        std::vector<ImportLevelLayer> layers;    // back to front
    };

    enum class ImportWorldLayout { Free, GridVania, LinearHorizontal, LinearVertical };

    struct ImportWorld {
        std::string name;
        std::string sourceId;      // LDtk's world iid
        ImportWorldLayout layout = ImportWorldLayout::Free;
        int gridWidth = 0;         // GridVania's cell, pixels
        int gridHeight = 0;
        std::vector<int> levels;   // indices in ImportPlan::levels, in the source's order
    };

    // A value of a generated Tile Rules asset's table (R1, R70)
    struct ImportValueDef {
        int value = 0;
        std::string name;          // an identifier, unique in the asset
        std::string color;         // "#rrggbb"
        std::string group;         // "" none
    };

    // A generated `.tilerules` (R70, R71): one per LDtk IntGrid layer definition a level uses
    struct ImportRuleAsset {
        std::string name;          // the IntGrid layer's identifier
        int64_t sourceUid = 0;     // its LDtk layer definition uid
        std::vector<ImportValueDef> values;
        // §6.2's document, keys in §6.2's order. Each entry of "layers" has "tileset": null, which
        // the apply replaces by the written tileset of the plan's `layerTilesets[i]` (-1: none)
        nlohmann::ordered_json document;
        std::vector<int> layerTilesets;
        // what a rules import changes against the file's baked tiles (R71): random choices, noise
        std::vector<std::string> notes;
        // the rule layers whose generated tiles can differ from the file's baked tiles: a rule
        // chooses at random, uses noise, was not converted, or is named "rule_inexact" in
        // ImportPlan::notImported (where Tile Rules and LDtk differ by design)
        std::vector<std::string> inexactLayers;
    };

    // A source item this view does not import, with the reason (R82)
    struct ImportNote {
        std::string kind;          // "level", "layer", "entity", "field", "field_def", "tile", "value", "value_cell",
                                   // "rule_group", "rule", "tileset", "reference", "biome", "parallax", "shape", ...
        std::string name;          // where it is: "Level/Layer", "Level/Entity.field", ...
        std::string reason;
        int64_t count = 1;
    };

    struct ImportPlan {
        std::string sourceFile;
        std::string format;        // "tiled", "ldtk", "aseprite"
        std::vector<ImportGrid> grids;
        std::vector<ImportTileset> tilesets;
        std::vector<std::string> warnings;
        std::vector<ImportSkipped> skipped;

        // the level-design view (see above)
        std::string sourceVersion;                 // LDtk's jsonVersion, "" when absent
        std::vector<ImportWorld> worlds;           // LDtk
        std::vector<ImportLevel> levels;           // LDtk
        std::vector<ImportRuleAsset> ruleAssets;   // LDtk
        std::vector<ImportEntityDef> entityDefs;   // LDtk
        std::vector<ImportFieldDef> levelFieldDefs;   // LDtk: the generated level script's properties (R78)
        std::vector<ImportEnum> enums;             // LDtk
        // Tiled: the Grid's object layers (kind Objects), in the Grid's space: Tiled's pixel (x, y)
        // is (x, H*th - y), H the map's rows (0 when infinite), as its cells are
        std::vector<ImportLevelLayer> objectLayers;
        std::vector<ImportNote> notImported;

        ImportCounts counts() const {
            ImportCounts c;
            c.grids = static_cast<int>(grids.size());
            c.tilesets = static_cast<int>(tilesets.size());
            c.skipped = static_cast<int>(skipped.size());
            c.warnings = static_cast<int>(warnings.size());
            for (const ImportTileset& t : tilesets) c.images += static_cast<int>(t.images.size());
            for (const ImportGrid& g : grids) {
                c.layers += static_cast<int>(g.layers.size());
                for (const ImportLayer& l : g.layers) {
                    for (const ImportCell& cell : l.cells) {
                        if (cellValueTile(cell.value) != NO_TILE) c.tiles++;
                        if (cell.terrain != TERRAIN_NONE_VALUE) c.terrainCells++;
                    }
                }
            }
            return c;
        }
    };

}

#endif // TILEMAP_IMPORT_PLAN_H
