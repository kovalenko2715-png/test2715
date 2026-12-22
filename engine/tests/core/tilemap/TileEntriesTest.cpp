// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

// The generated and baked tile store (docs/specs/S106-level-design.md R35, R40, R90, R135, §6.4):
// entries sorted by (cell, order) per chunk, the edits R40 needs returning what they replaced,
// revisions that move only when a chunk changes, the per-chunk encoding (a pinned byte layout, the
// base64 and raw round trips of AC28, malformed data refused) and copy on write. The sizes of R90
// are static_asserts in TileEntries.h.

#include "tilemap/TileEntries.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

namespace TileEntriesTest_cpp {

using namespace jasperengine;

namespace {

    TileEntry entryOf(int32_t tile, uint16_t order, int16_t ox = 0, int16_t oy = 0, uint8_t alpha = 255, uint32_t flags = 0){
        TileEntry e;
        e.value = makeCellValue(tile, flags);
        e.order = order;
        e.offsetX = ox;
        e.offsetY = oy;
        e.alpha = alpha;
        return e;
    }

    // the store of the pinned encoding below: chunk size 8, three entries in chunk (0, 0)
    TileEntries entriesSample(){
        TileEntries store(8);
        const TileEntry atOne[2] = {entryOf(7, 2, -3, 16, 128), entryOf(4, 0, 0, 0, 255, TILE_FLIP_X)};
        store.replaceAt(CellCoord{1, 0}, atOne);
        const TileEntry atTen[1] = {entryOf(0, 1)};
        store.replaceAt(CellCoord{2, 1}, atTen);
        return store;
    }

}

// R90: 16 bytes per entry (also a static_assert, so a layout change fails to build)
TEST(TileEntries, AnEntryIsSixteenBytes){
    EXPECT_EQ(sizeof(TileEntry), 16u);
    EXPECT_LE(sizeof(TileEntryChunk), 32u);
    TileEntries empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.memoryBytes(), sizeof(TileEntries)) << "a layer without entries allocates nothing for them";
}

// R35: per chunk, sorted by cell then order; a cell's entries with one order keep their given order
TEST(TileEntries, EntriesSortByCellThenOrder){
    TileEntries store = entriesSample();
    const std::span<const TileEntry> one = store.at(CellCoord{1, 0});
    ASSERT_EQ(one.size(), 2u);
    EXPECT_EQ(one[0].order, 0);
    EXPECT_EQ(one[1].order, 2);
    EXPECT_EQ(one[0].cellIndex, 1);
    const std::span<const TileEntry> ten = store.at(CellCoord{2, 1});
    ASSERT_EQ(ten.size(), 1u);
    EXPECT_EQ(ten[0].cellIndex, 10);
    EXPECT_TRUE(store.at(CellCoord{0, 0}).empty());
    EXPECT_EQ(store.entryCount(), 3u);
    const TileEntry stamp[3] = {entryOf(10, 1, 0, 0), entryOf(11, 1, 16, 0), entryOf(9, 0)};
    store.replaceAt(CellCoord{-5, -5}, stamp);
    const std::span<const TileEntry> negative = store.at(CellCoord{-5, -5});
    ASSERT_EQ(negative.size(), 3u);
    EXPECT_EQ(cellValueTile(negative[0].value), 9);
    EXPECT_EQ(cellValueTile(negative[1].value), 10);
    EXPECT_EQ(cellValueTile(negative[2].value), 11);
    EXPECT_EQ(store.chunkCount(), 2u);
    EXPECT_EQ(store.usedRect(), CellRect::of(CellCoord{-5, -5}, CellCoord{2, 1}));
}

// R40: painting a cell replaces the entries anchored there, erasing removes them, and both
// return what they replaced so the stroke's undo puts it back
TEST(TileEntries, ReplaceAndRemoveReturnWhatTheyReplaced){
    TileEntries store = entriesSample();
    const TileEntry painted[1] = {entryOf(30, 0)};
    const std::vector<TileEntry> old = store.replaceAt(CellCoord{1, 0}, painted);
    ASSERT_EQ(old.size(), 2u);
    EXPECT_EQ(cellValueTile(old[0].value), 4);
    ASSERT_EQ(store.at(CellCoord{1, 0}).size(), 1u);
    // undo
    EXPECT_EQ(store.replaceAt(CellCoord{1, 0}, old).size(), 1u);
    EXPECT_TRUE(store == entriesSample());
    const std::vector<TileEntry> erased = store.removeAt(CellCoord{2, 1});
    ASSERT_EQ(erased.size(), 1u);
    EXPECT_TRUE(store.at(CellCoord{2, 1}).empty());
    store.removeAt(CellCoord{1, 0});
    EXPECT_TRUE(store.empty()) << "a chunk whose last entry goes is dropped";
    EXPECT_TRUE(store.removeAt(CellCoord{4, 4}).empty());
}

// §6.4: a chunk's revision moves only when its entries change, so a builder rebuilds only those
TEST(TileEntries, RevisionsMoveOnlyOnChange){
    TileEntries store = entriesSample();
    const uint64_t chunkRevision = store.chunk(ChunkCoord{0, 0})->revision;
    const uint64_t storeRevision = store.getRevision();
    const std::vector<TileEntry> same(store.at(CellCoord{1, 0}).begin(), store.at(CellCoord{1, 0}).end());
    store.replaceAt(CellCoord{1, 0}, same);
    EXPECT_EQ(store.chunk(ChunkCoord{0, 0})->revision, chunkRevision);
    EXPECT_EQ(store.getRevision(), storeRevision);
    const TileEntry other[1] = {entryOf(3, 0)};
    store.replaceAt(CellCoord{9, 0}, other);
    EXPECT_EQ(store.chunk(ChunkCoord{0, 0})->revision, chunkRevision) << "another chunk changed";
    EXPECT_GT(store.chunk(ChunkCoord{1, 0})->revision, chunkRevision);
    store.replaceAt(CellCoord{1, 0}, other);
    EXPECT_GT(store.chunk(ChunkCoord{0, 0})->revision, chunkRevision);
}

// the solver's write: one pass per chunk, entries outside the rectangle kept, unchanged chunks untouched
TEST(TileEntries, ReplaceRectRewritesOnlyTheRectangle){
    TileEntries store = entriesSample();
    const TileEntry far[1] = {entryOf(3, 0)};
    store.replaceAt(CellCoord{20, 20}, far);
    const uint64_t farRevision = store.chunk(store.chunkOf(CellCoord{20, 20}))->revision;
    const std::vector<TileCellEntry> fresh = {TileCellEntry{CellCoord{2, 0}, entryOf(5, 0)}, TileCellEntry{CellCoord{2, 1}, entryOf(0, 1)}};
    const std::vector<ChunkCoord> changed = store.replaceRect(CellRect::of(CellCoord{2, 0}, CellCoord{30, 1}), fresh);
    ASSERT_EQ(changed.size(), 1u);
    EXPECT_EQ(changed[0], (ChunkCoord{0, 0}));
    EXPECT_EQ(store.at(CellCoord{1, 0}).size(), 2u) << "outside the rectangle";
    EXPECT_EQ(store.at(CellCoord{2, 0}).size(), 1u);
    EXPECT_EQ(store.at(CellCoord{2, 1}).size(), 1u);
    EXPECT_EQ(store.chunk(store.chunkOf(CellCoord{20, 20}))->revision, farRevision);
    // the same again changes nothing
    EXPECT_TRUE(store.replaceRect(CellRect::of(CellCoord{2, 0}, CellCoord{30, 1}), fresh).empty());
    const std::vector<TileCellEntry> removed = store.removeRect(CellRect::of(CellCoord{0, 0}, CellCoord{7, 7}));
    EXPECT_EQ(removed.size(), 4u);
    EXPECT_EQ(store.entryCount(), 1u);
}

// R135: the byte layout is a format: version 1, log2(8) = 3, three entries, then each entry
TEST(TileEntries, TheChunkEncodingIsPinned){
    const TileEntries store = entriesSample();
    EXPECT_EQ(store.encodeChunk(ChunkCoord{0, 0}), "AQMDAQAFAAABAAD/AAIIAAAABSCACQEBAAAAAAD/");
    EXPECT_EQ(store.encodeChunkBytes(ChunkCoord{0, 0}).size(), 30u);
    // an absent chunk is an empty document
    EXPECT_EQ(store.encodeChunk(ChunkCoord{5, 5}), "AQMA");
}

// AC28 (R135, R138): base64 for YAML and raw bytes for cooked scenes round-trip exactly
TEST(TileEntries, EncodeDecodeRoundTrips){
    std::mt19937 random(5);
    TileEntries source(16);
    for (int i = 0; i < 400; i++){
        const CellCoord cell{(int32_t)(random() % 80) - 40, (int32_t)(random() % 80) - 40};
        std::vector<TileEntry> list;
        const int count = 1 + (int)(random() % 3);
        for (int k = 0; k < count; k++)
            list.push_back(entryOf((int32_t)(random() % 5000), (uint16_t)(random() % 60), (int16_t)((int)(random() % 2000) - 1000), (int16_t)((int)(random() % 70000) - 35000),
                                   (uint8_t)(random() % 256), (random() % 2) ? TILE_TRANSPOSE | TILE_FLIP_Y : 0u));
        source.replaceAt(cell, list);
    }
    TileEntries fromText, fromBytes;
    std::string error;
    for (const ChunkCoord& coord : source.sortedChunks()){
        ASSERT_TRUE(fromText.decodeChunk(coord, source.encodeChunk(coord), error)) << error;
        ASSERT_TRUE(fromBytes.decodeChunkBytes(coord, source.encodeChunkBytes(coord), error)) << error;
    }
    EXPECT_TRUE(fromText == source);
    EXPECT_TRUE(fromBytes == source);
    EXPECT_EQ(fromText.getChunkSize(), 16) << "an empty store takes the data's chunk size";
    for (const ChunkCoord& coord : source.sortedChunks())
        EXPECT_EQ(fromText.encodeChunk(coord), source.encodeChunk(coord)) << "deterministic";
    // decoding an empty document drops the chunk
    const ChunkCoord first = source.sortedChunks().front();
    ASSERT_TRUE(fromText.decodeChunk(first, "AQQA", error)) << error;
    EXPECT_FALSE(fromText.chunk(first));
}

TEST(TileEntries, MalformedChunksAreRefusedAndLeaveTheStoreUnchanged){
    const TileEntries sample = entriesSample();
    const std::string good = sample.encodeChunkBytes(ChunkCoord{0, 0});
    std::vector<std::string> bad;
    bad.push_back(std::string());
    bad.push_back(std::string("\x02\x03\x00", 3));                       // a newer version
    bad.push_back(std::string("\x01\x02\x00", 3));                       // chunk size 4
    bad.push_back(good.substr(0, good.size() - 1));                      // cut off
    bad.push_back(good + std::string(1, '\0'));                          // trailing byte
    std::string unordered = good;
    unordered[21] = 0;                                                    // the third entry's delta 9 -> 0: back to cell 1 after order 2
    unordered[22] = 0;
    bad.push_back(unordered);
    std::string outside = good;
    outside[21] = 100;                                                    // past the 64 cells
    bad.push_back(outside);
    std::string count = good;
    count[2] = 0x7f;                                                      // more entries than bytes
    bad.push_back(count);
    for (size_t i = 0; i < bad.size(); i++){
        TileEntries store = entriesSample();
        std::string error;
        EXPECT_FALSE(store.decodeChunkBytes(ChunkCoord{0, 0}, bad[i], error)) << i;
        EXPECT_FALSE(error.empty()) << i;
        EXPECT_TRUE(store == sample) << i;
    }
    TileEntries store = entriesSample();
    std::string error;
    EXPECT_FALSE(store.decodeChunk(ChunkCoord{0, 0}, "AQM*", error));
    EXPECT_FALSE(store.decodeChunk(ChunkCoord{0, 0}, "AQUA", error)) << "chunk size 32 into a store of 8";
}

// the component's value: copies share until one writes
TEST(TileEntries, TheRefCopiesOnWrite){
    TileEntriesRef a;
    EXPECT_FALSE(a.isSet());
    EXPECT_TRUE(a.read().empty());
    const TileEntry one[1] = {entryOf(1, 0)};
    a.edit().replaceAt(CellCoord{0, 0}, one);
    TileEntriesRef b = a;
    EXPECT_EQ(a.shared(), b.shared());
    b.edit().removeAt(CellCoord{0, 0});
    EXPECT_NE(a.shared(), b.shared());
    EXPECT_EQ(a.read().entryCount(), 1u);
    EXPECT_TRUE(b == TileEntriesRef()) << "an empty store equals an unset ref";
    EXPECT_FALSE(a == b);
}

TEST(TileEntries, ChangingTheChunkSizeKeepsEveryEntry){
    TileEntries store = entriesSample();
    const TileEntry far[2] = {entryOf(3, 1), entryOf(4, 0)};
    store.replaceAt(CellCoord{-9, 13}, far);
    const std::vector<TileCellEntry> before = store.all();
    store.setChunkSize(32);
    EXPECT_EQ(store.getChunkSize(), 32);
    std::vector<TileCellEntry> after = store.all();
    ASSERT_EQ(after.size(), before.size());
    for (const TileCellEntry& item : before){
        const std::span<const TileEntry> now = store.at(item.cell);
        EXPECT_TRUE(std::any_of(now.begin(), now.end(), [&](const TileEntry& e){
            return e.value == item.entry.value && e.order == item.entry.order && e.offsetX == item.entry.offsetX && e.alpha == item.entry.alpha;
        }));
    }
    EXPECT_EQ(cellValueTile(store.at(CellCoord{-9, 13})[0].value), 4);
}

}  // namespace TileEntriesTest_cpp
