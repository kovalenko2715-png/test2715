// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileEntries.h"

#include "tilemap/TileCells.h"
#include "util/Base64.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <iterator>

using namespace jasperengine;

namespace {

    // one clock for every store: a revision names one write, whichever copy of a store made it
    std::atomic<uint64_t> entriesRevisionClock{0};

    uint64_t entriesNextRevision(){
        return entriesRevisionClock.fetch_add(1, std::memory_order_relaxed) + 1;
    }

    int entriesShiftOf(int size){
        int shift = 0;
        while ((1 << shift) < size)
            shift++;
        return shift;
    }

    bool entriesLess(const TileEntry& a, const TileEntry& b){
        return a.cellIndex != b.cellIndex ? a.cellIndex < b.cellIndex : a.order < b.order;
    }

    void entriesPutVarint(std::string& out, uint32_t value){
        while (value >= 0x80){
            out.push_back((char)(uint8_t)(value | 0x80));
            value >>= 7;
        }
        out.push_back((char)(uint8_t)value);
    }

    bool entriesGetVarint(std::string_view data, size_t& pos, uint32_t& value){
        value = 0;
        for (int i = 0; i < 5; i++){
            if (pos >= data.size())
                return false;
            const uint8_t byte = (uint8_t)data[pos++];
            if (i == 4 && (byte & 0xF0) != 0)
                return false;
            value |= (uint32_t)(byte & 0x7F) << (7 * i);
            if ((byte & 0x80) == 0)
                return true;
        }
        return false;
    }

    uint32_t entriesZigzag(int32_t value){
        return ((uint32_t)value << 1) ^ (uint32_t)(value >> 31);
    }

    int32_t entriesUnzigzag(uint32_t value){
        return (int32_t)(value >> 1) ^ -(int32_t)(value & 1u);
    }

    constexpr std::array<int8_t, 256> makeEntriesBase64Table(){
        std::array<int8_t, 256> table{};
        for (int8_t& entry : table)
            entry = -1;
        constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; i++)
            table[(uint8_t)alphabet[i]] = (int8_t)i;
        return table;
    }
    constexpr std::array<int8_t, 256> ENTRIES_BASE64 = makeEntriesBase64Table();

    // Base64::decode stops at the first byte outside the alphabet and returns what it has, which
    // would turn a damaged string into a shorter valid one
    bool entriesDecodeBase64(std::string_view text, std::string& out, std::string& error){
        if (text.empty() || text.size() % 4 != 0){
            error = "base64: the length " + std::to_string(text.size()) + " is not a positive multiple of 4";
            return false;
        }
        size_t padding = 0;
        if (text[text.size() - 1] == '=')
            padding++;
        if (text[text.size() - 2] == '=')
            padding++;
        const size_t digits = text.size() - padding;
        out.clear();
        out.reserve(text.size() / 4 * 3);
        uint32_t accumulator = 0;
        int bits = 0;
        for (size_t i = 0; i < digits; i++){
            const int8_t digit = ENTRIES_BASE64[(uint8_t)text[i]];
            if (digit < 0){
                error = "base64: an invalid character at offset " + std::to_string(i);
                return false;
            }
            accumulator = (accumulator << 6) | (uint32_t)digit;
            bits += 6;
            if (bits >= 8){
                bits -= 8;
                out.push_back((char)(uint8_t)(accumulator >> bits));
                accumulator &= (1u << bits) - 1u;
            }
        }
        return true;
    }

}

TileEntries::TileEntries(int size){
    if (!TileCells::isValidChunkSize(size))
        size = 32;
    chunkSize = size;
    chunkShift = entriesShiftOf(size);
}

void TileEntries::setChunkSize(int size){
    if (!TileCells::isValidChunkSize(size) || size == chunkSize)
        return;
    const std::vector<TileCellEntry> everything = all();
    chunkMap.clear();
    chunkSize = size;
    chunkShift = entriesShiftOf(size);
    revision = entriesNextRevision();
    // all() lists chunk by chunk, so re-bucketing can break one cell's run apart: sort again
    for (const TileCellEntry& item : everything){
        TileEntryChunk& target = chunkMap[chunkOf(item.cell)];
        TileEntry entry = item.entry;
        entry.cellIndex = cellIndexOf(item.cell);
        target.entries.push_back(entry);
        target.revision = revision;
    }
    for (auto& [coord, chunk] : chunkMap)
        std::stable_sort(chunk.entries.begin(), chunk.entries.end(), entriesLess);
}

ChunkCoord TileEntries::chunkOf(CellCoord cell) const{
    return ChunkCoord{cell.x >> chunkShift, cell.y >> chunkShift};
}

CellCoord TileEntries::chunkOrigin(ChunkCoord chunk) const{
    return CellCoord{(int32_t)((uint32_t)chunk.x << chunkShift), (int32_t)((uint32_t)chunk.y << chunkShift)};
}

CellRect TileEntries::chunkRect(ChunkCoord chunk) const{
    const CellCoord origin = chunkOrigin(chunk);
    CellRect rect;
    rect.minX = origin.x;
    rect.minY = origin.y;
    rect.maxX = origin.x + (chunkSize - 1);
    rect.maxY = origin.y + (chunkSize - 1);
    return rect;
}

uint16_t TileEntries::cellIndexOf(CellCoord cell) const{
    const int mask = chunkSize - 1;
    return (uint16_t)((cell.x & mask) + (cell.y & mask) * chunkSize);
}

CellCoord TileEntries::cellOf(ChunkCoord chunk, uint16_t cellIndex) const{
    const CellCoord origin = chunkOrigin(chunk);
    return CellCoord{origin.x + cellIndex % chunkSize, origin.y + cellIndex / chunkSize};
}

void TileEntries::touched(TileEntryChunk& chunk){
    revision = entriesNextRevision();
    chunk.revision = revision;
}

std::span<const TileEntry> TileEntries::at(CellCoord cell) const{
    auto it = chunkMap.find(chunkOf(cell));
    if (it == chunkMap.end())
        return {};
    const std::vector<TileEntry>& entries = it->second.entries;
    const uint16_t index = cellIndexOf(cell);
    auto first = std::lower_bound(entries.begin(), entries.end(), index, [](const TileEntry& e, uint16_t i){ return e.cellIndex < i; });
    auto last = std::upper_bound(first, entries.end(), index, [](uint16_t i, const TileEntry& e){ return i < e.cellIndex; });
    return std::span<const TileEntry>(entries.data() + (first - entries.begin()), (size_t)(last - first));
}

std::vector<TileEntry> TileEntries::replaceAt(CellCoord cell, std::span<const TileEntry> replacement){
    const ChunkCoord coord = chunkOf(cell);
    const uint16_t index = cellIndexOf(cell);
    std::vector<TileEntry> fresh(replacement.begin(), replacement.end());
    for (TileEntry& entry : fresh)
        entry.cellIndex = index;
    std::stable_sort(fresh.begin(), fresh.end(), entriesLess);

    auto it = chunkMap.find(coord);
    if (it == chunkMap.end()){
        if (fresh.empty())
            return {};
        TileEntryChunk& chunk = chunkMap[coord];
        chunk.entries = std::move(fresh);
        touched(chunk);
        return {};
    }
    std::vector<TileEntry>& entries = it->second.entries;
    auto first = std::lower_bound(entries.begin(), entries.end(), index, [](const TileEntry& e, uint16_t i){ return e.cellIndex < i; });
    auto last = std::upper_bound(first, entries.end(), index, [](uint16_t i, const TileEntry& e){ return i < e.cellIndex; });
    std::vector<TileEntry> old(first, last);
    if (old == fresh)
        return old;
    const auto at = entries.erase(first, last);
    entries.insert(at, fresh.begin(), fresh.end());
    touched(it->second);
    if (entries.empty())
        chunkMap.erase(it);
    return old;
}

std::vector<TileCellEntry> TileEntries::removeRect(const CellRect& rect){
    std::vector<TileCellEntry> removed;
    if (rect.isEmpty())
        return removed;
    for (const ChunkCoord& coord : sortedChunks()){
        const CellRect area = chunkRect(coord);
        if (area.maxX < rect.minX || area.minX > rect.maxX || area.maxY < rect.minY || area.minY > rect.maxY)
            continue;
        auto it = chunkMap.find(coord);
        std::vector<TileEntry>& entries = it->second.entries;
        std::vector<TileEntry> kept;
        kept.reserve(entries.size());
        for (const TileEntry& entry : entries){
            const CellCoord cell = cellOf(coord, entry.cellIndex);
            if (rect.contains(cell))
                removed.push_back(TileCellEntry{cell, entry});
            else
                kept.push_back(entry);
        }
        if (kept.size() == entries.size())
            continue;
        entries = std::move(kept);
        touched(it->second);
        if (entries.empty())
            chunkMap.erase(it);
    }
    return removed;
}

std::vector<ChunkCoord> TileEntries::replaceRect(const CellRect& rect, std::span<const TileCellEntry> replacement){
    std::vector<ChunkCoord> changed;
    if (rect.isEmpty())
        return changed;
    // the new entries by chunk (each list in (cellIndex, order, given) order)
    std::unordered_map<ChunkCoord, std::vector<TileEntry>, ChunkCoordHash> incoming;
    for (const TileCellEntry& item : replacement){
        if (!rect.contains(item.cell))
            continue;
        TileEntry entry = item.entry;
        entry.cellIndex = cellIndexOf(item.cell);
        incoming[chunkOf(item.cell)].push_back(entry);
    }
    const ChunkCoord low = chunkOf(CellCoord{rect.minX, rect.minY});
    const ChunkCoord high = chunkOf(CellCoord{rect.maxX, rect.maxY});
    for (int64_t cy = low.y; cy <= high.y; cy++){
        for (int64_t cx = low.x; cx <= high.x; cx++){
            const ChunkCoord coord{(int32_t)cx, (int32_t)cy};
            auto found = incoming.find(coord);
            std::vector<TileEntry> fresh;
            if (found != incoming.end()){
                fresh = std::move(found->second);
                std::stable_sort(fresh.begin(), fresh.end(), entriesLess);
            }
            auto it = chunkMap.find(coord);
            if (it == chunkMap.end()){
                if (fresh.empty())
                    continue;
                TileEntryChunk& chunk = chunkMap[coord];
                chunk.entries = std::move(fresh);
                touched(chunk);
                changed.push_back(coord);
                continue;
            }
            // the entries anchored outside the rectangle stay; the two lists never share a cell
            const CellRect area = chunkRect(coord);
            const bool whole = rect.minX <= area.minX && rect.maxX >= area.maxX && rect.minY <= area.minY && rect.maxY >= area.maxY;
            std::vector<TileEntry> merged;
            if (whole){
                merged = std::move(fresh);
            }else{
                std::vector<TileEntry> kept;
                kept.reserve(it->second.entries.size());
                for (const TileEntry& entry : it->second.entries){
                    if (!rect.contains(cellOf(coord, entry.cellIndex)))
                        kept.push_back(entry);
                }
                merged.reserve(kept.size() + fresh.size());
                std::merge(kept.begin(), kept.end(), fresh.begin(), fresh.end(), std::back_inserter(merged),
                           [](const TileEntry& a, const TileEntry& b){ return a.cellIndex < b.cellIndex; });
            }
            if (merged == it->second.entries)
                continue;
            it->second.entries = std::move(merged);
            touched(it->second);
            changed.push_back(coord);
            if (it->second.entries.empty())
                chunkMap.erase(it);
        }
    }
    return changed;
}

void TileEntries::clear(){
    if (chunkMap.empty())
        return;
    revision = entriesNextRevision();
    chunkMap.clear();
}

size_t TileEntries::entryCount() const{
    size_t count = 0;
    for (const auto& [coord, chunk] : chunkMap)
        count += chunk.entries.size();
    return count;
}

CellRect TileEntries::usedRect() const{
    CellRect rect;
    for (const auto& [coord, chunk] : chunkMap){
        for (const TileEntry& entry : chunk.entries)
            rect.merge(cellOf(coord, entry.cellIndex));
    }
    return rect;
}

size_t TileEntries::memoryBytes() const{
    size_t bytes = sizeof(TileEntries);
    for (const auto& [coord, chunk] : chunkMap)
        bytes += sizeof(TileEntryChunk) + sizeof(ChunkCoord) + sizeof(void*) * 2 + chunk.entries.capacity() * sizeof(TileEntry);
    return bytes;
}

const TileEntryChunk* TileEntries::chunk(ChunkCoord coord) const{
    auto it = chunkMap.find(coord);
    return it == chunkMap.end() ? nullptr : &it->second;
}

std::vector<ChunkCoord> TileEntries::sortedChunks() const{
    std::vector<ChunkCoord> coords;
    coords.reserve(chunkMap.size());
    for (const auto& [coord, chunk] : chunkMap)
        coords.push_back(coord);
    std::sort(coords.begin(), coords.end());
    return coords;
}

std::vector<TileCellEntry> TileEntries::all() const{
    std::vector<TileCellEntry> out;
    out.reserve(entryCount());
    for (const ChunkCoord& coord : sortedChunks()){
        for (const TileEntry& entry : chunkMap.at(coord).entries)
            out.push_back(TileCellEntry{cellOf(coord, entry.cellIndex), entry});
    }
    return out;
}

std::string TileEntries::encodeChunkBytes(ChunkCoord coord) const{
    const TileEntryChunk* found = chunk(coord);
    std::string out;
    out.push_back((char)TILE_ENTRIES_FORMAT);
    out.push_back((char)(uint8_t)chunkShift);
    const size_t count = found ? found->entries.size() : 0;
    entriesPutVarint(out, (uint32_t)count);
    uint16_t previous = 0;
    for (size_t i = 0; i < count; i++){
        const TileEntry& entry = found->entries[i];
        entriesPutVarint(out, (uint32_t)(entry.cellIndex - previous));
        previous = entry.cellIndex;
        entriesPutVarint(out, entry.order);
        uint32_t value = entry.value;
        for (int b = 0; b < 4; b++){
            out.push_back((char)(uint8_t)value);
            value >>= 8;
        }
        entriesPutVarint(out, entriesZigzag(entry.offsetX));
        entriesPutVarint(out, entriesZigzag(entry.offsetY));
        out.push_back((char)entry.alpha);
    }
    return out;
}

std::string TileEntries::encodeChunk(ChunkCoord coord) const{
    const std::string bytes = encodeChunkBytes(coord);
    return Base64::encode((const unsigned char*)bytes.data(), bytes.size());
}

bool TileEntries::decodeChunk(ChunkCoord coord, std::string_view base64, std::string& error){
    std::string bytes;
    if (!entriesDecodeBase64(base64, bytes, error))
        return false;
    return decodeChunkBytes(coord, bytes, error);
}

bool TileEntries::decodeChunkBytes(ChunkCoord coord, std::string_view bytes, std::string& error){
    if (bytes.size() < 2){
        error = "no header";
        return false;
    }
    const uint8_t version = (uint8_t)bytes[0];
    if (version != TILE_ENTRIES_FORMAT){
        error = "entry format version " + std::to_string(version) + " (this engine reads " + std::to_string(TILE_ENTRIES_FORMAT) + ")";
        return false;
    }
    const int shift = (uint8_t)bytes[1];
    const int size = shift < 8 ? 1 << shift : 0;
    if (!TileCells::isValidChunkSize(size)){
        error = "the header's chunk size log2 " + std::to_string(shift) + " is not 8, 16, 32 or 64 cells";
        return false;
    }
    if (size != chunkSize && !chunkMap.empty()){
        error = "the data's chunk size " + std::to_string(size) + " differs from the layer's " + std::to_string(chunkSize);
        return false;
    }
    size_t pos = 2;
    uint32_t count = 0;
    if (!entriesGetVarint(bytes, pos, count)){
        error = "bad entry count";
        return false;
    }
    // each entry takes at least 9 bytes: a count past that cannot be real (and must not allocate)
    if (count > (bytes.size() - pos) / 9){
        error = std::to_string(count) + " entries do not fit in " + std::to_string(bytes.size() - pos) + " bytes";
        return false;
    }
    const uint32_t cells = (uint32_t)(size * size);
    std::vector<TileEntry> entries;
    entries.reserve(count);
    uint32_t cellIndex = 0;
    for (uint32_t i = 0; i < count; i++){
        const size_t start = pos;
        uint32_t delta = 0, order = 0, offsetX = 0, offsetY = 0;
        if (!entriesGetVarint(bytes, pos, delta) || !entriesGetVarint(bytes, pos, order)){
            error = "entry " + std::to_string(i) + " at byte " + std::to_string(start) + " is cut off";
            return false;
        }
        cellIndex += delta;
        if (cellIndex >= cells || delta >= cells){
            error = "entry " + std::to_string(i) + "'s cell index " + std::to_string(cellIndex) + " is outside the chunk";
            return false;
        }
        if (order > 0xFFFFu){
            error = "entry " + std::to_string(i) + "'s order " + std::to_string(order) + " is above 65535";
            return false;
        }
        if (bytes.size() - pos < 4){
            error = "entry " + std::to_string(i) + "'s value is cut off";
            return false;
        }
        uint32_t value = 0;
        for (int b = 0; b < 4; b++)
            value |= (uint32_t)(uint8_t)bytes[pos + (size_t)b] << (8 * b);
        pos += 4;
        if (!entriesGetVarint(bytes, pos, offsetX) || !entriesGetVarint(bytes, pos, offsetY) || pos >= bytes.size()){
            error = "entry " + std::to_string(i) + "'s offset or alpha is cut off";
            return false;
        }
        const int32_t x = entriesUnzigzag(offsetX), y = entriesUnzigzag(offsetY);
        if (x < INT16_MIN || x > INT16_MAX || y < INT16_MIN || y > INT16_MAX){
            error = "entry " + std::to_string(i) + "'s offset is outside 16 bits";
            return false;
        }
        if (cellValueEmpty(value)){
            error = "entry " + std::to_string(i) + " holds no tile";
            return false;
        }
        TileEntry entry;
        entry.value = value;
        entry.cellIndex = (uint16_t)cellIndex;
        entry.order = (uint16_t)order;
        entry.offsetX = (int16_t)x;
        entry.offsetY = (int16_t)y;
        entry.alpha = (uint8_t)bytes[pos++];
        if (!entries.empty() && entriesLess(entry, entries.back())){
            error = "entry " + std::to_string(i) + " is out of (cell, order) order";
            return false;
        }
        entries.push_back(entry);
    }
    if (pos != bytes.size()){
        error = std::to_string(bytes.size() - pos) + " bytes left after the last entry";
        return false;
    }

    if (size != chunkSize){
        chunkSize = size;
        chunkShift = shift;
    }
    auto it = chunkMap.find(coord);
    if (entries.empty()){
        if (it != chunkMap.end()){
            touched(it->second);
            chunkMap.erase(it);
        }
        return true;
    }
    if (it != chunkMap.end() && it->second.entries == entries)
        return true;
    TileEntryChunk& target = chunkMap[coord];
    target.entries = std::move(entries);
    touched(target);
    return true;
}

bool TileEntries::operator==(const TileEntries& other) const{
    if (chunkMap.size() != other.chunkMap.size())
        return false;
    if (chunkMap.empty())
        return true;
    if (chunkSize != other.chunkSize)
        return false;
    for (const auto& [coord, chunk] : chunkMap){
        auto it = other.chunkMap.find(coord);
        if (it == other.chunkMap.end() || chunk.entries != it->second.entries)
            return false;
    }
    return true;
}

const TileEntries& TileEntriesRef::read() const{
    static const TileEntries empty;
    return store ? *store : empty;
}

TileEntries& TileEntriesRef::edit(){
    if (!store)
        store = std::make_shared<TileEntries>();
    else if (store.use_count() > 1)
        store = std::make_shared<TileEntries>(*store);
    return *store;
}

bool TileEntriesRef::operator==(const TileEntriesRef& other) const{
    const bool setA = store != nullptr, setB = other.store != nullptr;
    if (setA != setB)
        return (setA ? store : other.store)->empty();
    return read() == other.read();
}
