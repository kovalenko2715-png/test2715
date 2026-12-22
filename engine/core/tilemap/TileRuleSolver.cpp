// (c) JasperDev and contributors
// SPDX-License-Identifier: MIT

#include "tilemap/TileRuleSolver.h"

#include "tilemap/TileCells.h"
#include "tilemap/TileRuleNoise.h"
#include "tilemap/Tileset.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>

using namespace jasperengine;

namespace jasperengine::tilerules{

    // a set of plane values (0-255) a pattern cell accepts
    struct RsMask{
        uint64_t bits[4] = {0, 0, 0, 0};
        void add(int v){ bits[v >> 6] |= 1ull << (v & 63); }
        bool test(int v) const { return (bits[v >> 6] >> (v & 63)) & 1ull; }
        void invert(){ for (uint64_t& b : bits) b = ~b; }
        bool operator==(const RsMask& o) const { return bits[0] == o.bits[0] && bits[1] == o.bits[1] && bits[2] == o.bits[2] && bits[3] == o.bits[3]; }
    };

    struct RsCheck{
        int8_t dx = 0;                   // the turned offset, y up
        int8_t dy = 0;
        uint16_t mask = 0;               // index into the rule's masks
        uint16_t source = 0;             // the pattern cell (row-major, top first) it came from
    };

    struct RsVariant{
        uint8_t code = 0;                // bit 0 flip X, bit 1 flip Y, bit 2 transpose
        int m[4] = {1, 0, 0, 1};         // y-up matrix: (x, y) -> (m0 x + m1 y, m2 x + m3 y)
        uint32_t pickStroke = 0;
        uint32_t jitterXStroke = 0;
        uint32_t jitterYStroke = 0;
        uint32_t checksBegin = 0;
        uint32_t checksEnd = 0;
    };

    struct RsOut{
        int32_t tile = NO_TILE;          // NO_TILE: an unresolved name (draws nothing)
        int16_t cellX = 0;               // a stamp cell's offset from the anchor in cells, y up
        int16_t cellY = 0;
        uint32_t slot = 0;               // index into the layer's tile list (presence, opacity)
    };

    struct RsAlternative{
        uint32_t begin = 0;              // range in outs
        uint32_t end = 0;
    };

    struct RsRule{
        int id = -1;
        int group = -1;
        uint16_t order = 0;
        bool stop = true;
        int side = 1;
        std::vector<RsMask> masks;
        std::vector<RsCheck> checks;     // per variant, centre first then outwards
        std::vector<RsVariant> variants;
        std::vector<RsOut> outs;
        std::vector<RsAlternative> alternatives;
        std::vector<float> weights;
        // filters
        TileRuleEvery every;
        TileRuleChecker checker = TileRuleChecker::None;
        bool everyAlways = true;         // every cell passes every and checker (no division per cell)
        bool chanceAlways = true;
        uint32_t chance10k = 10000;
        uint32_t chanceStroke = 0;
        bool noise = false;
        uint32_t noiseSeed = 0;
        int noiseScale = 1;
        int noiseOctaves = 1;
        int32_t noiseCoverage = TILE_NOISE_ONE;
        // output
        int offsetX = 0, offsetY = 0;
        int jitterMinX = 0, jitterMaxX = 0, jitterMinY = 0, jitterMaxY = 0;
        uint8_t alpha = 255;
        // a single tile with no offset, jitter or transparency: it covers the cell when opaque
        bool canCover = false;
        TileOutside outside;             // resolved: the rule's, else the layer's
    };

    struct CompiledRuleLayer{
        std::vector<RsRule> rules;
        std::vector<int32_t> tiles;      // the slots: every tile id the rules name (NO_TILE for names)
        int maxSide = 0;
        int maxHalf = 0;
    };

}

namespace jasperengine::tilerules{
namespace {

    constexpr uint16_t RS_OUTSIDE = 256;     // a window cell outside the bounds of a bounded layer
    constexpr int RS_FAIL = -1;              // outside: fail
    constexpr int RS_BLOCK = 64;             // the solver works in blocks of 64 x 64 cells (each chunk inside one)

    // the transform bits of a variant code
    uint32_t rsFlags(uint8_t code){
        return ((code & 1) ? TILE_FLIP_X : 0u) | ((code & 2) ? TILE_FLIP_Y : 0u) | ((code & 4) ? TILE_TRANSPOSE : 0u);
    }

    // The y-up matrix of a transform code. In image space (y down) Tiled applies the transpose
    // first, then flip X, then flip Y; y-up coordinates are image coordinates with y negated, so
    // the y-up matrix is S * M * S with S = diag(1, -1).
    void rsMatrixOf(uint8_t code, int out[4]){
        int m[4] = {1, 0, 0, 1};
        const auto apply = [&](const int t[4]){
            const int r[4] = {t[0] * m[0] + t[1] * m[2], t[0] * m[1] + t[1] * m[3], t[2] * m[0] + t[3] * m[2], t[2] * m[1] + t[3] * m[3]};
            for (int i = 0; i < 4; i++)
                m[i] = r[i];
        };
        static constexpr int TRANSPOSE[4] = {0, 1, 1, 0};
        static constexpr int FLIP_X[4] = {-1, 0, 0, 1};
        static constexpr int FLIP_Y[4] = {1, 0, 0, -1};
        if (code & 4) apply(TRANSPOSE);
        if (code & 1) apply(FLIP_X);
        if (code & 2) apply(FLIP_Y);
        out[0] = m[0];
        out[1] = -m[1];
        out[2] = -m[2];
        out[3] = m[3];
    }

    uint8_t rsCodeOfMatrix(const int m[4]){
        for (uint8_t code = 0; code < 8; code++){
            int candidate[4];
            rsMatrixOf(code, candidate);
            if (candidate[0] == m[0] && candidate[1] == m[1] && candidate[2] == m[2] && candidate[3] == m[3])
                return code;
        }
        return 0;
    }

    void rsMultiply(const int a[4], const int b[4], int out[4]){
        const int r[4] = {a[0] * b[0] + a[1] * b[2], a[0] * b[1] + a[1] * b[3], a[2] * b[0] + a[3] * b[2], a[2] * b[1] + a[3] * b[3]};
        for (int i = 0; i < 4; i++)
            out[i] = r[i];
    }

    int rsClamp16(int64_t v){
        return (int)std::clamp<int64_t>(v, INT16_MIN, INT16_MAX);
    }

    RsMask rsMaskOf(const TileRulesData& data, const TilePatternCell& cell){
        RsMask mask;
        switch (cell.kind){
            case TilePatternKind::Ignore:
                mask.invert();
                break;
            case TilePatternKind::Value:
                if (cell.value >= 0 && cell.value < 256)
                    mask.add(cell.value);
                break;
            case TilePatternKind::NotValue:
                if (cell.value >= 0 && cell.value < 256)
                    mask.add(cell.value);
                mask.invert();
                break;
            case TilePatternKind::Group:
            case TilePatternKind::NotGroup:
                for (const TileValueDef& def : data.values){
                    if (def.group == cell.group && def.value > 0 && def.value < 256)
                        mask.add(def.value);
                }
                if (cell.kind == TilePatternKind::NotGroup)
                    mask.invert();
                break;
            case TilePatternKind::Any:
                mask.invert();
                mask.bits[0] &= ~1ull;
                break;
            case TilePatternKind::Empty:
                mask.add(0);
                break;
        }
        return mask;
    }

    uint32_t rsSlot(CompiledRuleLayer& layer, std::map<int32_t, uint32_t>& slots, int32_t tile){
        auto it = slots.find(tile);
        if (it != slots.end())
            return it->second;
        const uint32_t slot = (uint32_t)layer.tiles.size();
        layer.tiles.push_back(tile);
        slots.emplace(tile, slot);
        return slot;
    }

    RsRule rsCompileRule(const TileRulesData& data, const TileRuleLayer& ruleLayer, const TileRule& rule, int group, uint16_t order, CompiledRuleLayer& layer,
                         std::map<int32_t, uint32_t>& slots){
        RsRule out;
        out.id = rule.id;
        out.group = group;
        out.order = order;
        out.stop = rule.stop;
        out.side = rule.pattern.side;
        out.every = rule.every;
        out.every.x = std::max(out.every.x, 1);
        out.every.y = std::max(out.every.y, 1);
        out.checker = rule.checker;
        out.everyAlways = out.every.x == 1 && out.every.y == 1;
        const float chance = std::clamp(rule.chance, 0.0f, 1.0f);
        out.chance10k = (uint32_t)std::lround(chance * 10000.0f);
        out.chanceAlways = out.chance10k >= 10000;
        out.chanceStroke = ruleStroke(rule.salt, RandomPurpose::Chance, 0);
        out.noise = rule.noise.enabled;
        out.noiseSeed = rule.noise.seed;
        out.noiseScale = std::max(rule.noise.scale, 1);
        out.noiseOctaves = std::clamp(rule.noise.octaves, 1, TILE_NOISE_MAX_OCTAVES);
        out.noiseCoverage = (int32_t)std::lround(std::clamp(rule.noise.coverage, 0.0f, 1.0f) * (float)TILE_NOISE_ONE);
        out.offsetX = rule.offsetX;
        out.offsetY = rule.offsetY;
        out.jitterMinX = std::min(rule.jitterMinX, rule.jitterMaxX);
        out.jitterMaxX = std::max(rule.jitterMinX, rule.jitterMaxX);
        out.jitterMinY = std::min(rule.jitterMinY, rule.jitterMaxY);
        out.jitterMaxY = std::max(rule.jitterMinY, rule.jitterMaxY);
        out.alpha = (uint8_t)std::lround(std::clamp(rule.alpha, 0.0f, 1.0f) * 255.0f);
        out.outside = rule.outside.mode == TileOutside::Mode::Inherit ? ruleLayer.outside : rule.outside;
        if (out.outside.mode == TileOutside::Mode::Inherit)
            out.outside.mode = TileOutside::Mode::Extend;

        // the pattern's cells that test something, with their masks (deduplicated)
        struct Source{ int dx; int dy; uint16_t mask; uint16_t index; };
        std::vector<Source> sources;
        const TilePattern& pattern = rule.pattern;
        if (pattern.side >= 1 && pattern.side % 2 == 1 && pattern.side <= MAX_TILE_PATTERN_SIDE && pattern.cells.size() == (size_t)(pattern.side * pattern.side)){
            for (int row = 0; row < pattern.side; row++){
                for (int column = 0; column < pattern.side; column++){
                    const TilePatternCell& cell = pattern.at(row, column);
                    if (cell.kind == TilePatternKind::Ignore)
                        continue;
                    const RsMask mask = rsMaskOf(data, cell);
                    uint16_t index = 0;
                    while (index < out.masks.size() && !(out.masks[index] == mask))
                        index++;
                    if (index == out.masks.size())
                        out.masks.push_back(mask);
                    sources.push_back(Source{pattern.offsetX(column), pattern.offsetY(row), index, (uint16_t)(row * pattern.side + column)});
                }
            }
        }else{
            // an invalid pattern never matches (validate() refuses it before a write)
            out.masks.push_back(RsMask());
            sources.push_back(Source{0, 0, 0, 0});
        }
        // the centre first, then outwards: an empty cell fails most rules at the first read
        std::stable_sort(sources.begin(), sources.end(), [](const Source& a, const Source& b){
            return std::max(std::abs(a.dx), std::abs(a.dy)) < std::max(std::abs(b.dx), std::abs(b.dy));
        });

        // variants: the base, its mirrors, then the turns of each (R17)
        std::vector<uint8_t> mirrors = {0};
        if (rule.mirror == TileRuleMirror::X || rule.mirror == TileRuleMirror::XY) mirrors.push_back(1);
        if (rule.mirror == TileRuleMirror::Y || rule.mirror == TileRuleMirror::XY) mirrors.push_back(2);
        if (rule.mirror == TileRuleMirror::XY) mirrors.push_back(3);
        int rotation[4];
        rsMatrixOf(4 | 1, rotation);     // transpose then flip X: a quarter turn
        std::vector<std::vector<std::pair<std::pair<int, int>, uint16_t>>> seen;
        int turn[4] = {1, 0, 0, 1};
        for (int k = 0; k < (rule.rotate ? 4 : 1); k++){
            for (uint8_t mirrorCode : mirrors){
                int mirror[4];
                rsMatrixOf(mirrorCode, mirror);
                RsVariant variant;
                rsMultiply(turn, mirror, variant.m);
                variant.code = rsCodeOfMatrix(variant.m);
                std::vector<std::pair<std::pair<int, int>, uint16_t>> key;
                for (const Source& source : sources){
                    const int dx = variant.m[0] * source.dx + variant.m[1] * source.dy;
                    const int dy = variant.m[2] * source.dx + variant.m[3] * source.dy;
                    key.push_back({{dx, dy}, source.mask});
                }
                std::sort(key.begin(), key.end());
                if (std::find(seen.begin(), seen.end(), key) != seen.end())
                    continue;
                seen.push_back(key);
                variant.pickStroke = ruleStroke(rule.salt, RandomPurpose::Pick, variant.code);
                variant.jitterXStroke = ruleStroke(rule.salt, RandomPurpose::JitterX, variant.code);
                variant.jitterYStroke = ruleStroke(rule.salt, RandomPurpose::JitterY, variant.code);
                variant.checksBegin = (uint32_t)out.checks.size();
                for (const Source& source : sources){
                    RsCheck check;
                    check.dx = (int8_t)(variant.m[0] * source.dx + variant.m[1] * source.dy);
                    check.dy = (int8_t)(variant.m[2] * source.dx + variant.m[3] * source.dy);
                    check.mask = source.mask;
                    check.source = source.index;
                    out.checks.push_back(check);
                }
                variant.checksEnd = (uint32_t)out.checks.size();
                out.variants.push_back(variant);
            }
            int next[4];
            rsMultiply(rotation, turn, next);
            for (int i = 0; i < 4; i++)
                turn[i] = next[i];
        }

        // the alternatives
        if (!rule.tiles.empty()){
            for (const TileRuleTile& tile : rule.tiles){
                RsAlternative alternative;
                alternative.begin = (uint32_t)out.outs.size();
                RsOut o;
                o.tile = tile.tile.id >= 0 ? tile.tile.id : NO_TILE;
                o.slot = rsSlot(layer, slots, o.tile);
                out.outs.push_back(o);
                alternative.end = (uint32_t)out.outs.size();
                out.alternatives.push_back(alternative);
                out.weights.push_back(tile.weight);
            }
        }else{
            for (const TileRuleStamp& stamp : rule.stamps){
                RsAlternative alternative;
                alternative.begin = (uint32_t)out.outs.size();
                for (int row = 0; row < stamp.height; row++){
                    for (int column = 0; column < stamp.width; column++){
                        const size_t index = (size_t)(row * stamp.width + column);
                        if (index >= stamp.tiles.size() || !stamp.tiles[index].isSet())
                            continue;
                        RsOut o;
                        o.tile = stamp.tiles[index].id >= 0 ? stamp.tiles[index].id : NO_TILE;
                        o.cellX = (int16_t)(column - stamp.anchorX);
                        o.cellY = (int16_t)(row - stamp.anchorY);
                        o.slot = rsSlot(layer, slots, o.tile);
                        out.outs.push_back(o);
                    }
                }
                alternative.end = (uint32_t)out.outs.size();
                out.alternatives.push_back(alternative);
                out.weights.push_back(stamp.weight);
            }
        }
        out.canCover = !out.alternatives.empty() && out.alpha == 255 && rule.offsetX == 0 && rule.offsetY == 0 && !rule.hasJitter();
        for (const RsAlternative& alternative : out.alternatives){
            if (alternative.end - alternative.begin != 1 || out.outs[alternative.begin].cellX != 0 || out.outs[alternative.begin].cellY != 0)
                out.canCover = false;
        }
        return out;
    }

    bool rsEveryPasses(const RsRule& rule, int32_t x, int32_t y, bool* checkerFailed = nullptr){
        if (rule.everyAlways)
            return true;
        const int64_t rx = (int64_t)x - rule.every.offsetX, ry = (int64_t)y - rule.every.offsetY;
        int64_t shiftX = 0, shiftY = 0;
        if (rule.checker == TileRuleChecker::Rows)
            shiftX = floorDiv(ry, rule.every.y) & 1;
        else if (rule.checker == TileRuleChecker::Columns)
            shiftY = floorDiv(rx, rule.every.x) & 1;
        if (floorMod(rx + shiftX, rule.every.x) != 0 || floorMod(ry + shiftY, rule.every.y) != 0){
            if (checkerFailed)
                *checkerFailed = (shiftX || shiftY) && floorMod(rx, rule.every.x) == 0 && floorMod(ry, rule.every.y) == 0;
            return false;
        }
        return true;
    }

    bool rsChancePasses(const RsRule& rule, uint32_t seed, int32_t x, int32_t y){
        return rule.chanceAlways || tileset::cellHash(seed, rule.chanceStroke, x, y) % 10000u < rule.chance10k;
    }

    bool rsNoisePasses(const RsRule& rule, int32_t x, int32_t y){
        return !rule.noise || (int32_t)valueNoise(rule.noiseSeed, rule.noiseScale, rule.noiseOctaves, x, y) < rule.noiseCoverage;
    }

    // One solve's view of the plane: a dense window of the solved block grown by the largest
    // pattern half, the outside of a bounded layer marked RS_OUTSIDE, and per tile slot whether
    // the context's tileset has it and whether it is opaque.
    class RsSolver{
    public:
        RsSolver(const CompiledRuleLayer& compiled, const SolveContext& ctx): layer(compiled), context(ctx){
            present.resize(layer.tiles.size());
            opaque.resize(layer.tiles.size());
            for (size_t i = 0; i < layer.tiles.size(); i++){
                const int32_t id = layer.tiles[i];
                present[i] = id >= 0 && ctx.tileset.findTile(id) != nullptr;
                opaque[i] = present[i] && (size_t)id < ctx.opaque.size() && ctx.opaque[(size_t)id] != 0;
            }
        }

        void fill(const TileCells& values, const CellRect& block){
            const int half = layer.maxHalf;
            wx0 = (int64_t)block.minX - half;
            wy0 = (int64_t)block.minY - half;
            ww = block.width() + 2 * half;
            wh = block.height() + 2 * half;
            window.assign((size_t)(ww * wh), 0);
            const int n = values.getChunkSize();
            const ChunkCoord low = values.chunkOf(CellCoord{(int32_t)std::max<int64_t>(wx0, INT32_MIN), (int32_t)std::max<int64_t>(wy0, INT32_MIN)});
            const ChunkCoord high = values.chunkOf(CellCoord{(int32_t)std::min<int64_t>(wx0 + ww - 1, INT32_MAX), (int32_t)std::min<int64_t>(wy0 + wh - 1, INT32_MAX)});
            for (int64_t cy = low.y; cy <= high.y; cy++){
                for (int64_t cx = low.x; cx <= high.x; cx++){
                    const TileChunk* chunk = values.chunk(ChunkCoord{(int32_t)cx, (int32_t)cy});
                    if (!chunk || chunk->terrain.empty())
                        continue;
                    const CellCoord origin = values.chunkOrigin(ChunkCoord{(int32_t)cx, (int32_t)cy});
                    const int64_t x0 = std::max<int64_t>(origin.x, wx0), x1 = std::min<int64_t>((int64_t)origin.x + n - 1, wx0 + ww - 1);
                    const int64_t y0 = std::max<int64_t>(origin.y, wy0), y1 = std::min<int64_t>((int64_t)origin.y + n - 1, wy0 + wh - 1);
                    for (int64_t y = y0; y <= y1; y++){
                        const uint8_t* src = chunk->terrain.data() + (size_t)((y - origin.y) * n + (x0 - origin.x));
                        uint16_t* dst = window.data() + (size_t)((y - wy0) * ww + (x0 - wx0));
                        for (int64_t x = x0; x <= x1; x++)
                            *dst++ = *src++;
                    }
                }
            }
            if (context.bounded){
                const CellRect& b = context.bounds;
                for (int64_t y = 0; y < wh; y++){
                    const int64_t cy = wy0 + y;
                    for (int64_t x = 0; x < ww; x++){
                        const int64_t cx = wx0 + x;
                        if (b.isEmpty() || cx < b.minX || cx > b.maxX || cy < b.minY || cy > b.maxY)
                            window[(size_t)(y * ww + x)] = RS_OUTSIDE;
                    }
                }
            }
        }

        // the value a check reads at (x, y) (inside the window); RS_FAIL for outside: fail
        int read(const RsRule& rule, int64_t x, int64_t y) const{
            const uint16_t v = window[(size_t)((y - wy0) * ww + (x - wx0))];
            if (v != RS_OUTSIDE)
                return v;
            switch (rule.outside.mode){
                case TileOutside::Mode::Empty: return 0;
                case TileOutside::Mode::Value: return rule.outside.value;
                case TileOutside::Mode::Fail: return RS_FAIL;
                case TileOutside::Mode::Inherit:
                case TileOutside::Mode::Extend: break;
            }
            // the nearest inside cell lies within the pattern's reach of the solved cell, so in the window
            const CellRect& b = context.bounds;
            if (b.isEmpty())
                return 0;
            const int64_t qx = std::clamp<int64_t>(x, b.minX, b.maxX), qy = std::clamp<int64_t>(y, b.minY, b.maxY);
            if (qx < wx0 || qx >= wx0 + ww || qy < wy0 || qy >= wy0 + wh)
                return 0;
            const uint16_t inside = window[(size_t)((qy - wy0) * ww + (qx - wx0))];
            return inside == RS_OUTSIDE ? 0 : inside;
        }

        bool matches(const RsRule& rule, const RsVariant& variant, int32_t x, int32_t y) const{
            const size_t base = (size_t)(((int64_t)y - wy0) * ww + ((int64_t)x - wx0));
            for (uint32_t c = variant.checksBegin; c < variant.checksEnd; c++){
                const RsCheck& check = rule.checks[c];
                const uint16_t raw = window[base + (size_t)((int64_t)check.dy * ww + check.dx)];
                int v = raw;
                if (raw == RS_OUTSIDE){
                    v = read(rule, (int64_t)x + check.dx, (int64_t)y + check.dy);
                    if (v == RS_FAIL)
                        return false;
                }
                if (!rule.masks[check.mask].test(v))
                    return false;
            }
            return true;
        }

        // appends the variant's pick at (x, y); true when it covers the cell (R22)
        template<class Sink>
        bool add(const RsRule& rule, const RsVariant& variant, int32_t x, int32_t y, Sink&& sink, bool* missing = nullptr){
            const TilesetData& tileset = context.tileset;
            uint32_t pickIndex = 0;
            if (rule.alternatives.size() > 1){
                const int picked = tileset::weightedPick(rule.weights.data(), rule.weights.size(), tileset::cellHash(context.seed, variant.pickStroke, x, y));
                pickIndex = picked < 0 ? 0u : (uint32_t)picked;
            }
            if (rule.alternatives.empty())
                return false;
            int jx = 0, jy = 0;
            if (rule.jitterMaxX > rule.jitterMinX)
                jx = rule.jitterMinX + (int)(tileset::cellHash(context.seed, variant.jitterXStroke, x, y) % (uint32_t)(rule.jitterMaxX - rule.jitterMinX + 1));
            else
                jx = rule.jitterMinX;
            if (rule.jitterMaxY > rule.jitterMinY)
                jy = rule.jitterMinY + (int)(tileset::cellHash(context.seed, variant.jitterYStroke, x, y) % (uint32_t)(rule.jitterMaxY - rule.jitterMinY + 1));
            else
                jy = rule.jitterMinY;
            const int px = rule.offsetX + jx, py = rule.offsetY + jy;
            const int* m = variant.m;
            const int64_t turnedX = (int64_t)m[0] * px + (int64_t)m[1] * py;
            const int64_t turnedY = (int64_t)m[2] * px + (int64_t)m[3] * py;
            const uint32_t flags = rsFlags(variant.code);
            const RsAlternative& alternative = rule.alternatives[pickIndex];
            bool covers = false;
            for (uint32_t o = alternative.begin; o < alternative.end; o++){
                const RsOut& out = rule.outs[o];
                if (!present[out.slot]){
                    if (context.stats)
                        context.stats->missingTiles++;
                    if (missing)
                        *missing = true;
                    continue;
                }
                const int cellX = m[0] * out.cellX + m[1] * out.cellY;
                const int cellY = m[2] * out.cellX + m[3] * out.cellY;
                TileEntry entry;
                entry.value = makeCellValue(out.tile, flags);
                entry.order = rule.order;
                entry.offsetX = (int16_t)rsClamp16((int64_t)cellX * tileset.tileWidth + turnedX);
                entry.offsetY = (int16_t)rsClamp16((int64_t)cellY * tileset.tileHeight + turnedY);
                entry.alpha = rule.alpha;
                sink(entry);
                if (context.stats)
                    context.stats->entriesAdded++;
                covers = covers || (rule.canCover && opaque[out.slot]);
            }
            return covers;
        }

        // §6.5 for one cell
        template<class Sink>
        void solveCell(int32_t x, int32_t y, Sink&& sink){
            if (context.stats)
                context.stats->cellsSolved++;
            for (const RsRule& rule : layer.rules){
                if (!rsEveryPasses(rule, x, y))
                    continue;
                bool added = false, covered = false, filtersChecked = false;
                for (const RsVariant& variant : rule.variants){
                    if (!matches(rule, variant, x, y))
                        continue;
                    // chance and noise hash: evaluated once, after a pattern matched (the result
                    // is the same as testing them first, and most cells never get here)
                    if (!filtersChecked){
                        filtersChecked = true;
                        if (!rsChancePasses(rule, context.seed, x, y) || !rsNoisePasses(rule, x, y))
                            break;
                    }
                    covered = add(rule, variant, x, y, sink) || covered;
                    added = true;
                    if (rule.stop)
                        break;
                }
                if (added && (rule.stop || covered)){
                    if (!rule.stop && context.stats)
                        context.stats->opaqueStops++;
                    break;
                }
            }
        }

        const CompiledRuleLayer& layer;
        const SolveContext& context;
        std::vector<uint16_t> window;
        int64_t wx0 = 0, wy0 = 0, ww = 0, wh = 0;
        std::vector<uint8_t> present;
        std::vector<uint8_t> opaque;
    };

    // the context's compiled layer, or one made for this call
    const CompiledRuleLayer* rsCompiled(const SolveContext& ctx, std::shared_ptr<const CompiledRuleLayer>& holder){
        if (ctx.compiled)
            return ctx.compiled;
        holder = compile(ctx.rules, ctx.ruleLayer, ctx.enabledGroups);
        return holder.get();
    }

    CellRect rsIntersect(const CellRect& a, const CellRect& b){
        if (a.isEmpty() || b.isEmpty())
            return CellRect();
        CellRect r;
        r.minX = std::max(a.minX, b.minX);
        r.minY = std::max(a.minY, b.minY);
        r.maxX = std::min(a.maxX, b.maxX);
        r.maxY = std::min(a.maxY, b.maxY);
        return r;
    }

    CellRect rsGrow(const CellRect& rect, int by){
        if (rect.isEmpty())
            return rect;
        CellRect r;
        r.minX = (int32_t)std::max<int64_t>((int64_t)rect.minX - by, INT32_MIN);
        r.minY = (int32_t)std::max<int64_t>((int64_t)rect.minY - by, INT32_MIN);
        r.maxX = (int32_t)std::min<int64_t>((int64_t)rect.maxX + by, INT32_MAX);
        r.maxY = (int32_t)std::min<int64_t>((int64_t)rect.maxY + by, INT32_MAX);
        return r;
    }

    // visits the solved cells of `cells` block by block (64-aligned), rows from the bottom
    template<class F>
    void rsForEachBlock(const CellRect& cells, F&& f){
        if (cells.isEmpty())
            return;
        const int64_t bx0 = floorDiv(cells.minX, RS_BLOCK), bx1 = floorDiv(cells.maxX, RS_BLOCK);
        const int64_t by0 = floorDiv(cells.minY, RS_BLOCK), by1 = floorDiv(cells.maxY, RS_BLOCK);
        for (int64_t by = by0; by <= by1; by++){
            for (int64_t bx = bx0; bx <= bx1; bx++){
                CellRect block;
                block.minX = (int32_t)std::max<int64_t>(bx * RS_BLOCK, cells.minX);
                block.maxX = (int32_t)std::min<int64_t>(bx * RS_BLOCK + RS_BLOCK - 1, cells.maxX);
                block.minY = (int32_t)std::max<int64_t>(by * RS_BLOCK, cells.minY);
                block.maxY = (int32_t)std::min<int64_t>(by * RS_BLOCK + RS_BLOCK - 1, cells.maxY);
                f(block);
            }
        }
    }

    bool rsValid(const SolveContext& ctx){
        return supportsLayout(ctx.layout) && ctx.ruleLayer >= 0 && (size_t)ctx.ruleLayer < ctx.rules.layers.size();
    }

    // the cells actually solved: those of `cells` inside the bounds of a bounded layer
    CellRect rsSolvedCells(const SolveContext& ctx, const CellRect& cells){
        return ctx.bounded ? rsIntersect(cells, ctx.bounds) : cells;
    }

}
}

// ==================================================================== public

uint32_t tilerules::ruleStroke(uint32_t salt, RandomPurpose purpose, uint32_t variant){
    return tileset::cellHash(salt, ((uint32_t)purpose << 8) | (variant & 0xFFu), 0x7275, 0x6c65);
}

uint32_t tilerules::ruleHash(uint32_t seed, uint32_t salt, RandomPurpose purpose, uint32_t variant, int32_t x, int32_t y){
    return tileset::cellHash(seed, ruleStroke(salt, purpose, variant), x, y);
}

bool tilerules::chancePasses(uint32_t hash, float chance){
    const uint32_t chance10k = (uint32_t)std::lround(std::clamp(chance, 0.0f, 1.0f) * 10000.0f);
    return chance10k >= 10000 || hash % 10000u < chance10k;
}

std::shared_ptr<const tilerules::CompiledRuleLayer> tilerules::compile(const TileRulesData& rules, int ruleLayer, std::span<const std::string> enabledGroups){
    auto layer = std::make_shared<CompiledRuleLayer>();
    if (ruleLayer < 0 || (size_t)ruleLayer >= rules.layers.size())
        return layer;
    const TileRuleLayer& source = rules.layers[(size_t)ruleLayer];
    std::map<int32_t, uint32_t> slots;
    uint16_t order = 0;
    for (size_t g = 0; g < source.groups.size(); g++){
        const TileRuleGroup& group = source.groups[g];
        if (!group.enabled)
            continue;
        if (group.optional && std::find(enabledGroups.begin(), enabledGroups.end(), group.name) == enabledGroups.end())
            continue;
        for (const TileRule& rule : group.rules){
            if (!rule.enabled || order == UINT16_MAX)
                continue;
            layer->rules.push_back(rsCompileRule(rules, source, rule, (int)g, order++, *layer, slots));
            layer->maxSide = std::max(layer->maxSide, rule.pattern.side);
        }
    }
    layer->maxHalf = layer->maxSide / 2;
    return layer;
}

int tilerules::compiledMaxSide(const CompiledRuleLayer& compiled){
    return compiled.maxSide;
}

bool tilerules::supportsLayout(TileGridLayout layout){
    return layout == TileGridLayout::Rectangle || layout == TileGridLayout::Isometric;
}

bool tilerules::solveEntries(const TileCells& values, const SolveContext& ctx, CellRect cells, std::vector<TileCellEntry>& out){
    if (!rsValid(ctx))
        return false;
    std::shared_ptr<const CompiledRuleLayer> holder;
    const CompiledRuleLayer* compiled = rsCompiled(ctx, holder);
    const CellRect solved = rsSolvedCells(ctx, cells);
    if (compiled->rules.empty() || solved.isEmpty())
        return true;
    RsSolver solver(*compiled, ctx);
    rsForEachBlock(solved, [&](const CellRect& block){
        solver.fill(values, block);
        for (int64_t y = block.minY; y <= block.maxY; y++){
            for (int64_t x = block.minX; x <= block.maxX; x++){
                const CellCoord cell{(int32_t)x, (int32_t)y};
                solver.solveCell(cell.x, cell.y, [&](const TileEntry& entry){ out.push_back(TileCellEntry{cell, entry}); });
            }
        }
    });
    return true;
}

bool tilerules::solve(const TileCells& values, const SolveContext& ctx, CellRect cells, TileEntries& out, std::vector<ChunkCoord>* changedChunks){
    if (!rsValid(ctx))
        return false;
    std::vector<TileCellEntry> entries;
    solveEntries(values, ctx, cells, entries);
    out.setChunkSize(values.getChunkSize());
    std::vector<ChunkCoord> changed = out.replaceRect(cells, entries);
    if (changedChunks)
        *changedChunks = std::move(changed);
    return true;
}

CellRect tilerules::affected(const TileRulesData& rules, int ruleLayer, CellRect changedValues){
    return rsGrow(changedValues, rules.maxPatternSide(ruleLayer, {}, true) / 2);
}

CellRect tilerules::affected(const TileRulesData& rules, int ruleLayer, CellRect changedValues, std::span<const std::string> enabledGroups){
    return rsGrow(changedValues, rules.maxPatternSide(ruleLayer, enabledGroups, false) / 2);
}

CellRect tilerules::solveRegion(const TileCells& values, const SolveContext& ctx){
    if (ctx.bounded)
        return ctx.bounds;
    return rsGrow(values.usedRectWithTerrain(), ctx.rules.maxPatternSide(ctx.ruleLayer, ctx.enabledGroups, false) / 2);
}

tilerules::Explanation tilerules::explain(const TileCells& values, const SolveContext& ctx, CellCoord cell, int ruleId){
    Explanation result;
    result.cell = cell;
    result.value = values.getTerrainValue(cell);
    result.rule.ruleId = ruleId;
    if (!rsValid(ctx))
        return result;
    std::shared_ptr<const CompiledRuleLayer> holder;
    const CompiledRuleLayer* compiled = rsCompiled(ctx, holder);
    const bool inside = !ctx.bounded || ctx.bounds.contains(cell);

    // the rules that added tiles, with the rule that finished the cell
    int finishedBy = -1;
    RsSolver solver(*compiled, ctx);
    CellRect one;
    one.minX = one.maxX = cell.x;
    one.minY = one.maxY = cell.y;
    if (inside){
        solver.fill(values, one);
        for (const RsRule& rule : compiled->rules){
            if (!rsEveryPasses(rule, cell.x, cell.y))
                continue;
            bool added = false, covered = false, filtersChecked = false;
            ExplainedRule explained;
            for (const RsVariant& variant : rule.variants){
                if (!solver.matches(rule, variant, cell.x, cell.y))
                    continue;
                if (!filtersChecked){
                    filtersChecked = true;
                    if (!rsChancePasses(rule, ctx.seed, cell.x, cell.y) || !rsNoisePasses(rule, cell.x, cell.y))
                        break;
                }
                if (!added){
                    explained.ruleId = rule.id;
                    explained.group = rule.group;
                    explained.order = rule.order;
                    explained.variant = rsFlags(variant.code);
                }
                covered = solver.add(rule, variant, cell.x, cell.y, [&](const TileEntry& entry){ explained.entries.push_back(entry); }, &explained.missingTile) || covered;
                added = true;
                if (rule.stop)
                    break;
            }
            if (added)
                result.rules.push_back(std::move(explained));
            if (added && (rule.stop || covered)){
                finishedBy = rule.id;
                break;
            }
        }
    }

    if (ruleId < 0)
        return result;

    // ---- one rule at this cell
    RuleTrace& trace = result.rule;
    int layerGroup = -1, layerIndex = -1;
    const TileRule* source = nullptr;
    {
        int l = -1;
        source = ctx.rules.findRule(ruleId, &l, &layerGroup, &layerIndex);
        if (!source || l != ctx.ruleLayer)
            return result;
    }
    trace.found = true;
    const TileRuleGroup& group = ctx.rules.layers[(size_t)ctx.ruleLayer].groups[(size_t)layerGroup];
    if (!source->enabled){
        trace.inactive = "rule_disabled";
        return result;
    }
    if (!group.enabled){
        trace.inactive = "group_disabled";
        return result;
    }
    if (group.optional && std::find(ctx.enabledGroups.begin(), ctx.enabledGroups.end(), group.name) == ctx.enabledGroups.end()){
        trace.inactive = "optional_group_not_enabled";
        return result;
    }
    const RsRule* rule = nullptr;
    for (const RsRule& candidate : compiled->rules){
        if (candidate.id == ruleId)
            rule = &candidate;
    }
    if (!rule || !inside){
        trace.failure = inside ? "pattern" : "outside";
        return result;
    }
    bool checkerFailed = false;
    if (!rsEveryPasses(*rule, cell.x, cell.y, &checkerFailed)){
        trace.failure = checkerFailed ? "checker" : "every";
        return result;
    }
    if (!rsChancePasses(*rule, ctx.seed, cell.x, cell.y)){
        trace.failure = "chance";
        return result;
    }
    if (!rsNoisePasses(*rule, cell.x, cell.y)){
        trace.failure = "noise";
        return result;
    }
    for (const RsVariant& variant : rule->variants){
        if (solver.matches(*rule, variant, cell.x, cell.y)){
            trace.matched = true;
            trace.variant = rsFlags(variant.code);
            break;
        }
    }
    if (trace.matched){
        const bool contributed = std::any_of(result.rules.begin(), result.rules.end(), [&](const ExplainedRule& r){ return r.ruleId == ruleId; });
        if (!contributed)
            trace.maskedBy = finishedBy;
        return result;
    }
    // the base variant's first failing pattern cell, in row order from the top
    const RsVariant& base = rule->variants.front();
    std::vector<const RsCheck*> ordered;
    for (uint32_t c = base.checksBegin; c < base.checksEnd; c++)
        ordered.push_back(&rule->checks[c]);
    std::sort(ordered.begin(), ordered.end(), [](const RsCheck* a, const RsCheck* b){ return a->source < b->source; });
    for (const RsCheck* check : ordered){
        const int64_t qx = (int64_t)cell.x + check->dx, qy = (int64_t)cell.y + check->dy;
        const int v = solver.read(*rule, qx, qy);
        if (v != RS_FAIL && rule->masks[check->mask].test(v))
            continue;
        trace.failure = v == RS_FAIL ? "outside" : "pattern";
        trace.failedCell = CellCoord{(int32_t)qx, (int32_t)qy};
        trace.patternRow = check->source / source->pattern.side;
        trace.patternColumn = check->source % source->pattern.side;
        trace.valueRead = v == RS_FAIL ? -1 : v;
        trace.expected = patternToken(ctx.rules, source->pattern.cells[check->source]);
        break;
    }
    return result;
}

std::vector<int32_t> tilerules::missingTiles(const SolveContext& ctx){
    std::vector<int32_t> missing;
    if (!rsValid(ctx))
        return missing;
    std::shared_ptr<const CompiledRuleLayer> holder;
    const CompiledRuleLayer* compiled = rsCompiled(ctx, holder);
    for (int32_t id : compiled->tiles){
        if (id >= 0 && !ctx.tileset.findTile(id))
            missing.push_back(id);
    }
    std::sort(missing.begin(), missing.end());
    return missing;
}

tilerules::Coverage tilerules::coverage(const TileCells& values, const SolveContext& ctx, CellRect cells, size_t cellLimit){
    Coverage result;
    if (!rsValid(ctx))
        return result;
    std::shared_ptr<const CompiledRuleLayer> holder;
    const CompiledRuleLayer* compiled = rsCompiled(ctx, holder);
    SolveContext local = ctx;
    local.compiled = compiled;
    result.missingTiles = missingTiles(local);

    const CellRect solved = rsSolvedCells(ctx, cells);
    std::map<int, CoverageValue> byValue;
    RsSolver solver(*compiled, local);
    rsForEachBlock(solved, [&](const CellRect& block){
        bool anyValue = false;
        for (int64_t y = block.minY; y <= block.maxY && !anyValue; y++){
            for (int64_t x = block.minX; x <= block.maxX && !anyValue; x++)
                anyValue = values.getTerrainValue(CellCoord{(int32_t)x, (int32_t)y}) != 0;
        }
        if (!anyValue)
            return;
        solver.fill(values, block);
        for (int64_t y = block.minY; y <= block.maxY; y++){
            for (int64_t x = block.minX; x <= block.maxX; x++){
                const CellCoord cell{(int32_t)x, (int32_t)y};
                const int value = values.getTerrainValue(cell);
                if (value == 0)
                    continue;
                result.valueCells++;
                bool drawn = false;
                solver.solveCell(cell.x, cell.y, [&](const TileEntry&){ drawn = true; });
                if (drawn)
                    continue;
                CoverageValue& entry = byValue[value];
                entry.value = value;
                entry.count++;
                if (entry.cells.size() < cellLimit)
                    entry.cells.push_back(cell);
            }
        }
    });
    for (auto& [value, entry] : byValue){
        const TileValueDef* def = ctx.rules.findValue(value);
        entry.name = def ? def->name : std::string();
        result.noTileForValue.push_back(std::move(entry));
    }
    return result;
}
