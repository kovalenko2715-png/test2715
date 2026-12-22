// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#ifndef TILEMAP_TILE_ENTRIES_H
#define TILEMAP_TILE_ENTRIES_H

// The generated and baked tile store of a Tilemap Layer (docs/specs/S106-level-design.md R35, R40,
// R90, R135, §6.4): tiles that are not a cell's single slot, the Tile Rules solver's output and an
// import's stacked or off-grid tiles. Kept apart from the cells (TileCells): a layer without
// entries allocates nothing.
//
// Storage: sparse square chunks (the same chunk size as the layer's cells, so a chunk of cells and
// its chunk of entries share a coordinate); each chunk holds its entries sorted by (cellIndex,
// order), where cellIndex = local x + local y * chunkSize (row 0 the bottom) and order is the rule's
// position in the solver's rule list (0 the first rule, drawn on top: R16, R36). Entries with the
// same cell and order keep the order they were added in (a stamp's tiles, a rule's variants).
// A chunk whose last entry goes is dropped.
//
// An entry is anchored at a cell (its cellIndex) and drawn at that cell's anchor plus its pixel
// offset; a stamp's tiles are all anchored at the matched cell with offsets reaching into the
// neighbouring cells (R20, R38), so editing a cell's entries touches only that cell.
//
// Changes: every write that changes a chunk stamps it, and the store, with a revision from one
// process-wide clock (as TileCells does), so a consumer comparing a chunk's revision with the one
// it last built finds exactly the chunks that changed, in this store or any copy-on-write copy
// (a later chunk builder rebuilds only those).
//
// Encoding of one chunk (R135): byte 0 the format version (TILE_ENTRIES_FORMAT = 1), byte 1
// log2(chunkSize), then a varint entry count, then per entry: varint cellIndex delta from the
// previous entry (the first from 0), varint order, u32 little-endian value (D3's bits: tile id + 1,
// flip X, flip Y, transpose), zigzag varint offsetX, zigzag varint offsetY, u8 alpha. Base64 text
// in YAML (the scene's `bakedTiles` map, keyed "<cx>,<cy>", chunks in (cy, cx) order), the raw
// bytes in cooked scenes. Deterministic: the same entries give the same bytes.
//
// Not thread-safe for writes; concurrent reads are safe while nothing writes.

#include "Export.h"
#include "tilemap/TileTypes.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jasperengine{

    // One generated or baked tile: 16 bytes (R90).
    struct TileEntry{
        uint32_t value = 0;                  // a cell value (D3): tile id + 1 and the flip / transpose bits
        uint16_t cellIndex = 0;              // the anchor cell inside its chunk: x + y * chunkSize
        uint16_t order = 0;                  // the rule's position in the solver's list; 0 draws on top
        int16_t offsetX = 0;                 // whole pixels from the cell's anchor, y up (R21, R37)
        int16_t offsetY = 0;
        uint8_t alpha = 255;                 // multiplies the tile's opacity (255 = 1)
        bool operator==(const TileEntry& o) const {
            return value == o.value && cellIndex == o.cellIndex && order == o.order && offsetX == o.offsetX && offsetY == o.offsetY && alpha == o.alpha;
        }
        bool operator!=(const TileEntry& o) const { return !(*this == o); }
    };
    static_assert(sizeof(TileEntry) == 16, "R90: 16 bytes per stored entry");

    struct JASPERENGINE_API TileEntryChunk{
        std::vector<TileEntry> entries;      // sorted by (cellIndex, order)
        uint64_t revision = 0;               // the clock's value at the chunk's last change
    };
    static_assert(sizeof(TileEntryChunk) <= 32, "R90: at most 32 bytes per chunk that has entries");

    constexpr uint8_t TILE_ENTRIES_FORMAT = 1;

    // An entry with its cell: what an edit gives and returns (undo records, the solver's per-cell output)
    struct TileCellEntry{
        CellCoord cell;
        TileEntry entry;                     // entry.cellIndex is set by the store
        bool operator==(const TileCellEntry& o) const { return cell == o.cell && entry == o.entry; }
    };

    class JASPERENGINE_API TileEntries{
    public:
        explicit TileEntries(int chunkSize = 32);

        // 8, 16, 32 or 64 (TileCells::isValidChunkSize); changing it moves every entry
        int getChunkSize() const { return chunkSize; }
        void setChunkSize(int size);

        ChunkCoord chunkOf(CellCoord cell) const;
        CellCoord chunkOrigin(ChunkCoord chunk) const;
        CellRect chunkRect(ChunkCoord chunk) const;
        uint16_t cellIndexOf(CellCoord cell) const;
        CellCoord cellOf(ChunkCoord chunk, uint16_t cellIndex) const;

        // the entries anchored at a cell, in (order, insertion) order; empty when none
        std::span<const TileEntry> at(CellCoord cell) const;

        // R40: replaces the entries anchored at `cell` with `entries` (their cellIndex is ignored and
        // set; they are kept in (order, given) order) and returns the ones it replaced, for undo.
        // An empty list removes. Nothing changes (no revision) when the lists are equal.
        std::vector<TileEntry> replaceAt(CellCoord cell, std::span<const TileEntry> entries);
        std::vector<TileEntry> removeAt(CellCoord cell) { return replaceAt(cell, {}); }
        // removes every entry anchored inside the rectangle; returns them with their cells
        std::vector<TileCellEntry> removeRect(const CellRect& rect);
        // Replaces the entries anchored inside `rect` by `entries` (each with its cell, all inside
        // the rectangle) in one pass per chunk: the solver's write. Chunks whose entries end up
        // equal keep their revision. Returns the chunks whose entries changed.
        std::vector<ChunkCoord> replaceRect(const CellRect& rect, std::span<const TileCellEntry> entries);

        void clear();
        bool empty() const { return chunkMap.empty(); }
        size_t entryCount() const;
        size_t chunkCount() const { return chunkMap.size(); }
        // the cells with at least one entry
        CellRect usedRect() const;
        size_t memoryBytes() const;

        const TileEntryChunk* chunk(ChunkCoord coord) const;
        const std::unordered_map<ChunkCoord, TileEntryChunk, ChunkCoordHash>& chunks() const { return chunkMap; }
        // the chunk coordinates in the save order (cy, cx)
        std::vector<ChunkCoord> sortedChunks() const;
        // every entry with its cell, chunk by chunk in the save order
        std::vector<TileCellEntry> all() const;

        // the clock's value at the store's last change
        uint64_t getRevision() const { return revision; }

        std::string encodeChunk(ChunkCoord coord) const;
        // replaces the chunk with the decoded entries (an empty list drops it); false with a reason
        // on malformed data (the store is then unchanged). The chunk size of the data must equal
        // the store's, unless the store is empty (it then takes the data's size)
        bool decodeChunk(ChunkCoord coord, std::string_view base64, std::string& error);
        // the raw (not base64) bytes, for cooked scenes (R138)
        std::string encodeChunkBytes(ChunkCoord coord) const;
        bool decodeChunkBytes(ChunkCoord coord, std::string_view bytes, std::string& error);

        bool operator==(const TileEntries& other) const;
        bool operator!=(const TileEntries& other) const { return !(*this == other); }

    private:
        int chunkSize = 32;
        int chunkShift = 5;
        std::unordered_map<ChunkCoord, TileEntryChunk, ChunkCoordHash> chunkMap;
        uint64_t revision = 0;

        void touched(TileEntryChunk& chunk);
    };

    // The component's value (TilemapLayerComponent::bakedTiles, a Rule layer's generated tiles): a
    // store shared by copies (undo snapshots, Play-mode copies) until one of them writes (copy on
    // write). read() never allocates; edit() makes the store, or a private copy of a shared one.
    class JASPERENGINE_API TileEntriesRef{
    public:
        TileEntriesRef() = default;
        explicit TileEntriesRef(std::shared_ptr<TileEntries> entries): store(std::move(entries)) {}

        const TileEntries& read() const;
        TileEntries& edit();
        bool isSet() const { return (bool)store; }
        const std::shared_ptr<TileEntries>& shared() const { return store; }

        // equal contents (an unset ref equals an empty store)
        bool operator==(const TileEntriesRef& other) const;
        bool operator!=(const TileEntriesRef& other) const { return !(*this == other); }

    private:
        std::shared_ptr<TileEntries> store;
    };

}

#endif // TILEMAP_TILE_ENTRIES_H
